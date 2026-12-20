# Android Vulkan

Status: **the Android app runs the desktop Vulkan video core. Seven driver packages (Turnip for Adreno, experimental
PanVK for Mali) are bundled from 2.1.0; none of them is validated with this game on a device.**
Renderer behaviour on the desktop is described in [GRAPHICS.md](GRAPHICS.md); this document covers what changes on
Android phones. Drivers, their selection, import, compatibility and recovery are in [Drivers](#drivers); the sections
under [Bring-up records](#bring-up-records) are dated and superseded where they disagree with the rest.

## Drivers

From 2.1.0 every `-Gpu` arm64 APK carries seven Vulkan driver packages next to the phone's own driver.
The player downloads nothing extra, needs no root, and the driver installed in Android is never changed: a bundled or
imported driver is loaded only into the game's own process through libadrenotools. Only PanVK Faux123 2.0.0 has run the
game correctly on a phone so far, on one Mali-G57 model ([results](#driver-results-on-the-realme-10)); the rest of what
is listed below comes from the packages' descriptors and static checks.

### Driver catalog

The source of truth for the seven packages is `android/drivers/<id>.txt`.

| Driver | Version | Family | GPUs listed by the package | Minimum API | Android | Origin | Experimental | Automatic | Known limits |
|---|---|---|---|---|---|---|---|---|---|
| System Driver | the phone's | the phone's vendor driver | any | the app's (30) | 11+ | Android | no | Mali and other GPUs; fallback on Adreno | what it offers depends on the phone |
| Turnip (Mesa) | 26.3.1 | Turnip | Adreno 6xx, 7xx | 34 | 14+ | [v3kt0r-87/Mesa-Turnip-Builder](https://github.com/v3kt0r-87/Mesa-Turnip-Builder) | no | Adreno 6xx, 7xx on API 34+ | none on a device recorded |
| Turnip Legacy (Mesa) | 26.3.1 | Turnip | Adreno 6xx, 7xx | 29 | 10+ (the app needs 11) | [TomerGamerTV/adreno-vulkan-drivers](https://github.com/TomerGamerTV/adreno-vulkan-drivers) | no | Adreno 6xx, 7xx when the current Turnip cannot be used | same Mesa commit as Turnip |
| Turnip faux123 | 1.3.1 turbo | Turnip | Adreno 6xx, 7xx, 8xx | 30 | 11+ | [faux123/turnip-faux123-driver](https://github.com/faux123/turnip-faux123-driver) | no | never | patched Mesa 26.3.0-devel |
| Stable Turnip v2 | 26.2.3 | Turnip | Adreno 6xx, 7xx, 8xx (810, 825, 829, 830, 840; 812 experimental; 710, 720, 722 unstable) | 34 | 14+ | [whitebelyash/AdrenoToolsDrivers](https://github.com/whitebelyash/AdrenoToolsDrivers) | yes | never; suggested on Adreno 830 | community build; see [below](#stable-turnip-v2-and-gpu-memory-mode) |
| PanVK Faux123 | 2.0.0 | PanVK | Mali-G57, G77, G610, G615, G710 | 29 | 10+ (the app needs 11) | [faux123/panvk-faux123-driver-ace](https://github.com/faux123/panvk-faux123-driver-ace) | yes | never | 4 KiB memory pages only |
| PanVK JimVulkan | r10 (Mesa 27.0.0-devel) | PanVK | Mali Bifrost (G31 to G76), Valhall (G57, G68, G77, G78), G610 to G720, Immortalis-G925, G1-Ultra | 31 | 12+ | [JimVulkan/mali-panvk](https://github.com/JimVulkan/mali-panvk) | yes | never | needs the platform `libhardware.so` and `libc++.so`; broken picture on a Realme 10 |
| PanVK Kbase | 26.3.1, build 122i | PanVK | Mali v6 to v14 (G72, G52, G57, G78, G710, G615, G715, Immortalis-G720, G925, G1-Ultra) | 29 | 10+ (the app needs 11) | [zenithblue-oss/panvk-kbase-android](https://github.com/zenithblue-oss/panvk-kbase-android) | yes | never | Android/Bionic ARM64 library only; v15 not fully supported upstream; crashes on a Realme 10 |

A package's **minimum API** is the lowest Android level its driver declares and links against. The **app** requires
API 30 (Android 11) in every case.

**GPU model.** Each descriptor carries what its upstream declares: `generations` for the Turnips (Adreno generation,
read from the KGSL chip id, never from the GPU name) and `models` for the PanVK builds (the Mali models in the upstream
README or release, checked against them for 2.1.0). The Mali model comes from the Vulkan vendor id (`0x13b5`, Arm) and
device name that the game kept at its last start (`files/vulkan-driver/gpu-identity`); `Mali-G715-Immortalis`,
`Immortalis-G715` and `Mali-G715` are the same model. Each driver then shows one of three states in the **Drivers** list behind the **i** button:

- **Declared**: its upstream lists this GPU. This is not a test on the phone.
- **Compatibility unknown**: the GPU is not in its list, the model is not known yet (before the first game start), or
  the package declares none (imported drivers). It can still be chosen by hand, as an experimental choice.
- **Incompatible**, with the reason: another GPU family, an Adreno generation the package is not built for, a Midgard
  Mali (`Mali-T…`, which no PanVK supports), an Android API below its minimum, or a memory page size it cannot load on.

The launcher, the game's driver policy and the probe use the same functions (`vulkan_driver_policy.h`). No GPU outside
an upstream's list is presented as compatible.

### Pinned packages

| Id | Release | Package (SHA-256) | Library (SHA-256) |
|---|---|---|---|
| `turnip` | `29_nov_2026` | `Turnip-26.3.1-EMULATOR.zip` (`a5f5b7b3…6601`) | `vulkan.turnip.so` (`1598dca8…0cd8`) |
| `turnip-legacy` | `drivers-2026-11-24-r2` | `turnip-26.3.1.zip` (`82304941…500c`) | `vulkan.turnip.so` (`95b68b3c…8e2e`) |
| `turnip-faux123` | `v1.3.1` | `turnip_faux123_v1.3.1-turbo.adpkg.zip` (`b1c473f9…7180`) | `libvulkan_freedreno.so` (`c82ca60b…00e2`) |
| `turnip-stable-v2` | `stu_v2` | `stable-turnip-V2.zip` (`42684696…a581e`) | `libvulkan_freedreno.so` (`c2dc3ff0…8e9e`) |
| `panvk-faux123` | `v2.0.0` | `panvk_faux123_universal_v2.0.0.adpkg.zip` (`8f22191c…5f1b`) | `libvulkan_panfrost.so` (`31fdc15e…15ba`) |
| `panvk-jimvulkan` | `v1.6.0` | `mali-panvk-27.0.0-devel-r10.zip` (`7e97db4d…749f1c`) | `libvulkan_panfrost.so` (`80acd461…c7ac0d`) |
| `panvk-kbase` | `panvk-kbase-v26.3.1` | `Mesa-PanVK-Android-v26.3.1-795ca7ff-adrenotools.zip` (`7e2e9987…d9e4`) | `libvulkan_panfrost.so` (`62c2b3f9…3348`) |

Full hashes, URLs, corresponding source and `DT_NEEDED` lists are in the descriptors; licenses are in
`android/licenses/drivers/` and in the APK under `assets/licenses/drivers/`
([THIRD_PARTY_NOTICES.md](../android/THIRD_PARTY_NOTICES.md)).

**Turnip.** The 642L reports KGSL chip id `0x06030500`, which Mesa lists in its A635 family
(`freedreno_devices.py`). On KGSL, Turnip needs 8-channel macrotiles on that family
([Mesa MR 45816](https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/45816)); Mesa 26.2.7, 26.2.8, 26.3.0 and
26.3.1 carry the fix.

**Turnip Legacy** is the same Mesa commit (`fec8830e`) as the current Turnip, compiled by its publisher's public CI with
an API 29 target: its library imports Bionic symbols up to `LIBC_P` only.

**PanVK.** The three builds open `/dev/mali0` (`mali_kbase`) themselves and load through the same libadrenotools path as
Turnip, without KGSL. PanVK on `mali_kbase` is experimental upstream: the Vulkan version and features it exposes depend
on the GPU generation, tessellation is emulated with compute shaders and sparse resources are not supported. PanVK Kbase
uses the Android/Bionic library of the generic package, never a glibc build.

### Choosing a driver

The launcher's **Display** page starts with the **GPU Driver** section on Android.

- **The list** shows names only: **Automatic (Recommended)**, **System Driver**, then the bundled and imported drivers
  that are for this phone's GPU family and can run on it, for example *PanVK Faux123 2.0.0*. An imported driver is marked
  **Imported**, and one that failed at an earlier start is marked **(failed)**.
- **Last used driver** is what the last game start loaded, not the current choice. **Your GPU** is the phone's GPU and
  **Your Android** its Android version. A change applies on the next game launch.
- **The "i" button** beside the title opens a popup of topics that open one by one:
  - **Drivers**: every driver for this phone's GPU family with its origin (bundled or imported), version, vendor,
    author, minimum Android, GPUs, library, full package SHA-256, state and whether this GPU is declared by its upstream
    or of unknown compatibility. An imported driver also shows its full package name and **Remove** (then **Confirm
    removal**). Drivers that cannot run here follow, each with the reason.
  - **Failure recovery**: the recorded failures with **Retry**, **Restore Automatic** and **Restore System Driver**.
  - **Last game start**: the Vulkan version it reported and which driver reported it, **Correct** and **Problem** (your
    own word on the picture, shown as *(picture OK)* or *(picture problem)* next to the driver; pressing the same
    button again removes the mark, and the System Driver can be marked too) and **Capture next start**.
  - Automatic, System Driver, Turnip, PanVK, compatibility, Android requirements, imported drivers and graphics
    diagnostics, as short explanations.

  The close button stays in the corner while the content scrolls; a tap outside, Back, B and Escape also close it.
- **Import Driver** adds a package ([below](#importing-a-driver)). The **Driver imported** popup shows its short name
  and version with **Use this driver** and **Close**.
- **Short names.** The list shows an imported driver under a name taken from its own metadata: bracketed notes,
  descriptions, commit ids, branch names and Vulkan versions are left out, and two imports that would read alike get
  the first characters of their package hash. The full name is in the **Drivers** details.
- **Retry** appears when a driver failed at an earlier start ([recovery](#crash-recovery)).

The **Play** page shows the chosen driver on one line (under Automatic, also the driver it is expected to load) with
**Change**, which opens this section. The **About** page shows the requested driver, family, version, origin, package
SHA-256, renderer profile, fallback reason and missing Vulkan features of the last start.

**Automatic** (`android/native/vulkan_driver_policy.h`, the same functions in the game, the probe and the launcher):

1. On a phone listed in the device recommendations below: the bundled driver recommended for it, unless it failed at an
   earlier start, cannot run there, or you marked its picture as a problem.
2. On Adreno 830 with Android 14 or newer: Stable Turnip v2 with SYSMEM, by the `auto-gpus` line of its descriptor,
   unless it failed at an earlier start, cannot run there, or you marked its picture as a problem.
3. On Adreno 6xx and 7xx with Android 14 or newer: Turnip (Mesa).
4. Otherwise, on Adreno 6xx and 7xx: Turnip Legacy (Mesa) (Android 11 to 13, or when the current Turnip failed at an
   earlier start).
5. Otherwise the System Driver: Mali, the other Adreno 8xx and other generations, other GPUs, or every bundled
   Turnip failed.

Turnip faux123, the PanVK builds and imported drivers are not chosen automatically, except a recommended driver on its
own phone. Stable Turnip v2 is chosen automatically only on Adreno 830, and by hand on the other Adreno GPUs it supports.

**Device recommendations** (`DriverRecommendation.java`, one table): a recommendation needs a hardware test of this game
on that phone in which the System Driver failed and the bundled driver drew the game correctly. The manufacturer, model,
SoC and Android API level must all match, and the GPU's Vulkan vendor and device ids once a start has reported them.
The only entry:

| Phone | SoC, GPU | Android | Automatic uses | Evidence |
|---|---|---|---|---|
| realme RMX3630 (Realme 10) | MT6789 (Helio G99), Mali-G57 MC2 `0x13b5`/`0x90930010` | 14 (API 34) | PanVK Faux123 2.0.0 | [results below](#driver-results-on-the-realme-10) |

Other Mali-G57 phones, other MT6789 phones and other Android versions keep the default order. **System Driver** stays
available by hand. If PanVK Faux123 fails there, the next start recovers on the System Driver as for any other driver.

**A manual choice** loads that driver only. When the phone cannot run it, the game stops at boot with the reason; when it
fails while loading, that start stops and the next one recovers. There is no silent fallback to another driver.
**System Driver** always loads the phone's driver and can be chosen on any GPU.

Settings from 2.0.0 are kept: its Turnip choice with an imported package becomes that imported driver, without one the
bundled Turnip; `vendor` becomes the System Driver; anything else is Automatic. A removed driver that was selected, or a
bundled driver a later build no longer carries, returns the choice to Automatic.

### Stable Turnip v2 and GPU memory mode

**Stable Turnip v2** is whitebelyash's community build of Mesa 26.2.3 (`fbc44a3bcc`), the plain `stu_v2` package, not
the *sync* variant. It is experimental. Its `meta.json` states API 28, but the library is built for Android API 34, so
the app requires Android 14. Its author reports a broken picture on Adreno 830 when the driver renders with GMEM (tile
memory) and advises `TU_DEBUG=sysmem`.

In [Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84), [dongyoupkim](https://github.com/dongyoupkim) investigated the broken
translucent layers and transitions and reported them gone on a Galaxy Z Fold 7 (Snapdragon 8 Elite, Adreno 830,
Android 17) with this driver and `TU_DEBUG=sysmem`, in their own fork. That is a workaround shown on one phone, not yet
confirmed with this app's build or on other Adreno 830 phones.

**Automatic loads Stable Turnip v2 on Adreno 830.** The descriptor (`android/drivers/turnip-stable-v2.txt`) names the
model in `auto-gpus 830`; the Android part of the app reads the GPU from the KGSL chip id (`0x440500xx`), and only
when the kernel gives none from the Vulkan name an earlier start stored, so the rule follows the GPU and not the phone
model. The game process checks the same model again before it loads the package, requires Android 14 (API 34), the
package's memory page size and libadrenotools, and requests SYSMEM (below). Adreno 810, 812, 825, 829, 840 and every
other GPU keep their previous Automatic choice, because the only evidence is for the 830. The evidence is a report on
one phone, not a validation on every Adreno 830 phone: recovery detects a driver that fails before the first frame, never
a wrong picture, so a picture you mark as a problem (in the **Last game start** details) makes Automatic skip the driver, and
**System Driver** stays available by hand. A start that failed blocks the driver: it is not tried again until you press
**Retry**. A normal earlier start on the System Driver is only history and does not prevent the change after an update.
The driver list still marks Stable Turnip v2 as *(suggested for this GPU)* when you have not selected it and Automatic
does not load it. Turnip faux123 is not an automatic fallback.

The Windows report of the same issue (Qualcomm Adreno X2-45) is a different driver and is not covered by this change.

**GPU Memory Mode** is the list below the driver selection on the Drivers page, shown when the selected driver is a
bundled Turnip. The **i** beside **GPU Driver** only explains the options.

| Mode | Effect |
|---|---|
| Automatic (Recommended) | SYSMEM where the driver's descriptor requires it (Stable Turnip v2 on Adreno 830, 710, 720 and 722); otherwise nothing is set and the driver chooses |
| GMEM (GPU Internal Memory) | asks the driver to render in the GPU's internal (tile) memory; not offered where the driver cannot use it |
| SYSMEM (System Memory) | asks the driver to render in system memory |

The choice belongs to the selected driver: choosing another one starts at Automatic, and it does not apply to Automatic
driver selection or to the recovery start after a failure. Under Automatic on Adreno 830 the app still asks for SYSMEM,
whatever was stored: the Stable Turnip v2 descriptor requires it there, and GMEM is never requested. The app asks through `TU_DEBUG`, set in the game process
before the driver library is opened, keeping any other flag already there (also one set with the
`debug.mesa.tu.debug` system property) and only for that driver: the System Driver, PanVK and imported drivers get
nothing. Turnip does not report the mode it used, so the log and the **About** page state what was requested. Shader and
pipeline caches are unchanged: the mode does not affect compiled pipelines.

### Importing a driver

The bundled drivers need no import. Import only when you want another build.

1. Download the package on the phone from a source you trust. A driver is native code that runs inside the game's
   process.
2. **Display** → **GPU Driver** → **Import Driver**, confirm, and pick the file in Android's file picker.
3. The app checks the package and reports why it refuses one. Nothing in a package runs during the import.
4. A successful import shows the driver's name and version and offers **Use this driver**. Closing it keeps your current
   choice; the driver can be chosen later. An import sits beside a bundled driver of the same project and never replaces
   it.

**Format.** A `.zip` or `.adpkg.zip` in the AdrenoTools layout: a `meta.json` and the library, at the archive root or in
one folder. `meta.json` is read for `libraryName` (it may be omitted when the package holds exactly one `*vulkan*.so`),
`name`, `driverVersion` or `packageVersion`, `minApi`, `vendor`, `description` and `author`.

**Checks** (`DriverPackage.java`):

- before extraction: at most 64 files, 128 MiB per file, 256 MiB for the archive and 256 MiB extracted; no ZIP64,
  encrypted entries, symbolic links, duplicate names, path traversal or compression ratio above 200;
- every `*.so` is an ELF64 AArch64 shared object aligned for the phone's page size;
- the main library exports the Android `HMI` hardware module;
- every `DT_NEEDED` library is in the package, is an Android platform library or exists on the phone;
- the GPU family fits the phone, and `minApi` is not above the phone's API.

Several versions can be installed side by side. The id ends with the package hash: importing the same package again
keeps the existing installation with its recorded failures and picture mark, and repairs it only if it is damaged. Imported drivers stay in `files/vulkan-driver/packages/` across app updates; uninstalling the app deletes
them with the rest of its data. **Remove** in the **Drivers** list deletes one.

### Compatibility

Four different claims, which this documentation keeps apart:

| Claim | Meaning | State for the bundled drivers |
|---|---|---|
| Declared by the driver | the upstream's GPU list (`generations`, `models`), `min-api` and `page-size` | in the [catalog](#driver-catalog); checked against the phone's GPU, API and page size |
| Checked statically | hashes, ELF, page alignment, dependencies, Bionic symbol versions against `minApi` | checked on the pinned packages and enforced by every APK build |
| Proven on hardware | the game ran on that phone with that driver | PanVK Faux123 2.0.0 on one [Realme 10](#driver-results-on-the-realme-10); no other |
| Meets the renderer | the driver offers a Vulkan profile the renderer accepts ([below](#renderer-profiles)) | known only at run time |

A driver that loads is not necessarily one the game can run on.

| Android (API) | Adreno 6xx, 7xx | Adreno 8xx | Mali and Immortalis |
|---|---|---|---|
| 11 (30) | Auto: Turnip Legacy; can choose faux123 | Auto: system; can choose faux123 | Auto: system; can choose PanVK faux123 or Kbase |
| 12, 12L (31, 32) and 13 (33) | as above | as above | as above, plus PanVK JimVulkan |
| 14 and newer (34+) | Auto: Turnip; can choose Legacy, faux123 or Stable Turnip v2 | Auto: Stable Turnip v2 with SYSMEM on Adreno 830, system on the other 8xx; can choose faux123 or Stable Turnip v2 | as for 12 |

| Device group | GPU | Rows above that apply |
|---|---|---|
| Qualcomm Snapdragon | Adreno | by Adreno generation; 5xx and older use the system driver |
| MediaTek Dimensity | Mali or Immortalis | Mali column |
| MediaTek Helio with Mali (for example Helio G99, Mali-G57) | Mali | Mali column |
| Retroid Pocket | depends on the model's SoC (for example the 4 Pro: Dimensity 1100, Mali-G77) | by its GPU |
| Other GPUs | PowerVR, Xclipse and others | system driver; imported packages only |

None of these groups is a list of tested devices.

**Memory page size.** Two separate limits:

- **The app** runs only on kernels with 4 KiB pages. Its CPU translator (FEXCore) needs them: on a 16 KiB-page kernel the
  game stops at startup with `FEXCore needs 4 KiB pages` ([ANDROID.md](ANDROID.md)), whatever driver is chosen. The APK
  itself is aligned for 16 KiB pages.
- **The drivers**: Turnip (Mesa), Turnip Legacy (Mesa), Turnip faux123, PanVK JimVulkan and PanVK Kbase are aligned for
  16 KiB pages (`page-size 16384`); PanVK faux123 only for 4 KiB pages (`page-size 4096`) and is listed as incompatible,
  with that reason, on a 16 KiB-page device. No upstream states a page-size limit; the values come from the libraries'
  ELF alignment, checked at build time.

The maintainer's earlier Mali-G57 MC2 result (Realme 10) is in
[Realme 10 results](#realme-10-results-and-03-package-physical-device): it was measured with the system driver only.

### Crash recovery

The launcher process never loads Vulkan, so a bad driver cannot stop the app from opening. Only the game's `:native`
process loads a driver (`vulkan_driver.cpp`, `DriverHealth.java`):

1. Before loading a package it writes `files/vulkan-driver/attempt` with the driver, the stage and its process id.
2. The stage moves from `loading` to `instance` (the driver answered) to `device` (the renderer created its device).
   A fatal GPU assertion before any presented frame (the game ends with status 23) moves it to `fatal`.
3. The game's first frame closes the record and remembers the driver as the last one that presented a frame
   (`last_presented`). That proves the driver starts, not that its picture is right: only your mark under
   **Last game start** says that, and a first frame never changes it.
4. A start that ends earlier is judged when the launcher next runs, with the system's exit reason and tombstone.

A driver is marked as failed when a load error is recorded, the process dies while loading it, the start fails before the
device exists, a fatal GPU assertion stops the game before the first frame (whatever exit reason Android records, for
example `EXIT_SELF` with status 23), or, after the device exists, the crash is in the driver library, the device is lost,
or no frame appears within 180 seconds. A crash after the first frame, or one that does not point to the driver, does not
mark it. A kill from outside (SIGKILL, closing the game from the recent apps, a kill by the system) does not mark it on
its own either: it is not taken as a crash or as a lack of memory.

At the next start a failed driver is skipped: Automatic takes the next safe one (Turnip, then Turnip Legacy, then the
system driver), and a manual choice starts once on the Automatic driver while **your choice stays as it was**. The GPU
Driver section names the driver the next start uses, with **Retry** (try it again) and the option to choose another;
**Failure recovery** behind the **i** button shows why it failed. The system driver is never
marked as failed, and nothing restarts the game by itself, so recovery cannot loop.

### Troubleshooting

- **The game closes or stays black right after you changed the driver.** Open the app again. If it stayed black, leave it
  up to 180 seconds: the game stops itself and marks the driver. In **Display** → **GPU Driver** choose
  **Automatic (Recommended)** or **System Driver** (or the **i** button → **Failure recovery** → **Restore System Driver**) and press PLAY.
- **The boot stops with `STOP: Vulkan driver:`.** The message says why the chosen driver cannot run. Choose
  Automatic or another driver.
- **Picture problems or a crash later in the game.** These do not mark the driver as failed: change it yourself, and
  mark the picture as a problem under **Last game start** so the result stays visible.
- **An imported driver misbehaves.** the **i** button → **Drivers** → the driver → **Remove**.
- **You want a failed driver again** (for example after an update): press **Retry**.
- **Reporting it.** Send a Bug Report: the run's log names the requested and loaded driver and why. Do not clear the
  app's data to fix a driver: that also deletes the installed game and your saves.

### How it is implemented

| Part | File | Role |
|---|---|---|
| Descriptors | `android/drivers/<id>.txt` | pins, hashes, role (`bundled`, `legacy`, `extra`) |
| Store | `VulkanDriverStore.java` | reads the pins, extracts on demand, holds the choice, lists the catalog |
| Packages | `DriverPackage.java` (`Pin`, import checks) | verification and installation |
| Choice | `DriverSelection.java` | `files/vulkan-driver/selection`, 2.0.0 migration |
| Recovery | `DriverHealth.java` | `attempt` and `health` files |
| Launcher list | `DriverCatalog.java`, `launcher/android_driver_catalog.h` | catalog text and the GPU Driver section |
| Policy | `vulkan_driver_policy.h` (`Choose`, `Incompatibility`, `ModelFit`, `LoadedDriverError`) | the one selection and compatibility rule |
| Caches | `pipeline_cache_policy.h` (`DriverCacheNamespace`), `vk_instance.cpp` | one shader and pipeline store per loaded driver |
| Loading | `vulkan_driver.cpp` | libadrenotools, verification, `dcp_vulkan_driver_gipa()` |

**Extraction.** A driver is extracted only when a start needs it: Turnip into `files/vulkan-driver/default/`, Turnip
Legacy into `files/vulkan-driver/legacy/`, a driver chosen by hand into `files/vulkan-driver/bundled/<id>/`, so no two
drivers share a library path. The archive hash is checked before extraction, the library hash after it and before each
load; a new version replaces the old one only after it validates. A driver the phone cannot run is never extracted.
One not extracted yet can be chosen; one missing from the APK, or whose package fails these checks, is listed with the
reason and is not loaded.

**Loading** follows NecroArchive/uncharted-android (`CustomDriverProcAddr`):
`adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, ...)`, then `dlsym(vkGetInstanceProcAddr)`. The library
loads into its own linker namespace and only the loader's `vulkan.*` lookup is redirected. `-Gpu` arm64 packages use
legacy native-library packaging so the hooks can be found in `nativeLibraryDir`. libadrenotools loads the vendor driver
without an error when a custom library cannot be opened, so after a load the provider requires the expected `driverID`
(Turnip 18, PanVK 20, Qualcomm 8) and the library in `/proc/self/maps`. The renderer, Vulkan-Hpp, VMA, the probe and the
smoke test all take their entry point from `dcp_vulkan_driver_gipa()`: one driver per process, kept until it ends.

#### Renderer profiles

The renderer picks a Vulkan 1.3, 1.2 or 1.1 profile from what the loaded driver reports
([GRAPHICS.md](GRAPHICS.md), "Vulkan compatibility") and uses the
[fallbacks](#vulkan-11-mobile-compatibility-paths-and-10) for what is missing. By its source, Mesa 26.3.1 offers the
1.3 path on Adreno 6xx (no Float64, and no 8-bit storage on the A635 family). Nothing is faked and no validation is
turned off; what a driver lacks is listed as `missing=` in `user/gpu_runtime.txt` and on the About page.

#### Caches

Each driver the game really loads keeps its own shader and pipeline store, in its own folder under `user/cache/`
(`<serial>[-vk12|-vk11]-drv-<driver key>-<digest>`). The digest covers the driver key (System Driver, `bundled:turnip`,
`legacy:turnip-legacy`, `extra:<id>` or `custom:<id>`), the package version and library SHA-256, and the Vulkan vendor
id, device id and name, `driverID`, `driverVersion` and `pipelineCacheUUID`
(`DriverCacheNamespace`, `pipeline_cache_policy.h`). So the four Turnips, the three PanVK builds, two versions or
libraries of one driver and two imported drivers never share a store, and **Automatic** uses the store of the driver it
loaded: after a fallback to the system driver, the system driver's.

- A start with the same driver reuses its store; the identity stamp inside it is still checked.
- Another driver or version opens another folder. Existing folders are never deleted, so returning to a driver finds its
  store again; folders of drivers no longer used stay until the app's data is cleared.
- Everything in the store depends on the driver: the SPIR-V is built for the shader profile (features of the loaded
  driver) and the warm-up choice records driver failures, so nothing is shared between drivers.
- The `VkPipelineCache` lives in memory only, and the app sets no Mesa disk cache (`MESA_SHADER_CACHE_DIR`).
- The first start of 2.1.0 builds new stores: the 2.0.0 store, which had no driver in its name, is left unused.

#### Diagnostics and Bug Report

The log and `user/gpu_runtime.txt` name the requested driver, the loaded one (key, source, family, name), the reason and
any recovery, the profile, what is missing and the fallbacks in use. Share Device Diagnostics (Off by default) reports the
loaded driver only as `turnip` or `system`: a PanVK run reports no driver, and a choice of PanVK, faux123 or an imported
driver is not reported.

### Building a driver yourself (optional)

Not part of the normal build. `tools/build-turnip-android.sh` (Linux or WSL, NDK r30) builds Mesa 26.3.1 Turnip into an
importable zip with Mesa's license and prints its SHA-256:

```bash
NDK=$HOME/android/android-ndk-r30 bash tools/build-turnip-android.sh
```

It needs git, python3-venv, bison, flex, glslangValidator, pkg-config, ninja and zip.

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
tessellation performance). What a given phone's driver exposes is shown by the
device-capability dump in [ANDROID_TESTING.md](ANDROID_TESTING.md).

## Video core state on Android

- **Package.** `.\tools\build-android.ps1 -Fex -Gpu` builds the shared renderer sources as `dcpgpu_android`
  (`android/native/gpu.cmake`) into `libdcp_android.so`. Vulkan is the only renderer. Without `-Gpu` the package has no
  video core.
- **Platform layer.** Window, input subset and PNG decoding are Android implementations (`gpu_window_android.cpp`,
  `gpu_sdl_android.cpp`, `gpu_png_android.cpp`); SDL3 is not used. Audio goes through AAudio (`aaudio_sink.c`).
- **Surface.** `GameActivity` owns the `SurfaceView` in the `:native` process and hands the `ANativeWindow` to the
  renderer, which replaces its `VkSurfaceKHR` and swapchain when Android replaces the surface.
- **Time limits.** 180 s for the first presented frame and 10 s for a requested stop.
- **Shader resource tables.** On ARM64 an interpreter (`ir/passes/srt_program.h`) replaces the x86 JIT walker.
- **Buffers without sparse binding.** The buffer cache allocates committed arenas, with a budget of a quarter of the
  largest device-local heap (256 MiB to 1 GiB). Desktop builds keep sparse arenas.
- **Missing features** use the [compatibility paths](#vulkan-11-mobile-compatibility-paths-and-10).

Log lines starting with `GPU milestone:` mark the physical device, logical device, first shader, draw, submission and
flip. A presented flip does not show that the picture is correct.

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
Android, or set `DCP_PIXEL_DIAG=1` before starting the game on Windows and Linux, and remove it afterwards. On Android,
**Display** → **GPU Driver** → **i** → **Last game start** → **Capture next start** asks for the samples at one game start only,
without editing any file.

For Issue #84 (flat red and yellow triangles on Adreno), `quad_list_route = geometry` in the same `dcp.ini` draws quad
lists through a geometry shader instead of tessellation (`DCP_QUAD_LIST_ROUTE=geometry` on Windows and Linux). It is
experimental and off by default; the log shows `quad lists: geometry route` at start, and `docs/GRAPHICS.md` describes
it. Remove the line to return to the default. `quad_list_route = triangles` (launcher: **Display** → **Quad Rendering**
→ **Indexed Triangles (Experimental)**) draws quad lists as indexed triangles without tessellation or geometry shaders;
the log shows `quad lists: triangles route` and the video core's `Quad lists: ... route requested, using ...` line.
Neither route is confirmed to fix Issue #84 on a device yet.

**Android Performance Hints** (launcher: **Display**, Off by default; `android_performance_hints = 1` in `dcp.ini`)
uses Android 13's performance hint sessions (`APerformanceHint`, loaded at run time; nothing changes on Android 11 and
12). The game opens two sessions: the main guest thread (simulation, target 1/59.94 s) and the frame threads (the
game's render thread and workers, the GPU command processor, the Vulkan recorder, draw recorder and present threads,
target the measured frame interval, 4-34 ms). Each frame reports the busiest thread's CPU time, so time spent waiting
for VSync, the GPU or I/O never counts as work; frames after a gap of more than 200 ms (loading, pause) report nothing.
The sessions close in the background and on exit, threads join and leave as they start and end, and Android 13 (no
`setThreads`) recreates a session when its threads change. `DCP_ADPF=0` or `1` in the environment overrides the
setting. The log has `performance hints:` lines (at most 24 per run) and the boot summary one
`android_performance_hints:` line with the state, thread counts and targets. It is not validated on a device yet.

## Mobile-specific work

- **Surface lifecycle.** The Android surface is destroyed when the app goes to the background and recreated on return.
  The swapchain must be torn down and rebuilt without losing the device, and the game must pause while there is no
  surface. On the desktop the swapchain is rebuilt only on resize, mode changes and device loss.
- **Pre-rotation.** Phones report a transform for landscape; the swapchain should use the surface's
  `currentTransform` to avoid a compositor rotation pass.
- **Aspect ratio and cutouts.** Phones are typically 19.5:9 to 21:9. The existing True Ultrawide and aspect handling
  ([GRAPHICS.md](GRAPHICS.md), "True Ultrawide") applies to these ratios; display cutouts and rounded corners need
  safe-area insets for the HUD and the launcher. Whether True Ultrawide is enabled by default on phones is decided in
  phase 06. 4:3 and 16:10 handhelds and tablets use True Aspect Ratio ([GRAPHICS.md](GRAPHICS.md#true-aspect-ratio)): choose
  the shape in the launcher's Display page, or leave Aspect Ratio on **Automatic (Match Display)**, which follows the screen in landscape.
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

## Bring-up records

Dated notes of the port's first phases, kept for their measurements.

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

## Driver results on the Realme 10

One phone: Realme 10 (RMX3630), MediaTek Helio G99, Mali-G57 MC2, Android 14 (API 34). The observations are the
maintainer's hardware tests of a development build of 2.1.0; the causes come from that phone's logs. They say nothing
about other Mali phones.

| Driver | Observed | Cause |
|---|---|---|
| Automatic (System Driver) and System Driver | black screen with audio | not established (below) |
| PanVK Faux123 2.0.0 (bundled) | runs with a correct picture; 20.6 FPS average over the 16 samples of one session | |
| PanVK JimVulkan r10 | starts, then heavy corruption of the game picture; the on-screen controls are correct; 11.3 FPS average over 3 samples | not established (below) |
| PanVK Kbase 26.3.1 | stops at startup, game status 23 | the driver could not load this phone's graphics buffer mapper and refused to guess the image layout, so swapchain creation failed (`VK_ERROR_INVALID_EXTERNAL_HANDLE`) |

Build 686 (2.1.0 development), collection `android_027`. The FPS figures and the memory the system recorded at exit
(about 4.6 GB PSS with Faux123, 4.0 GB with JimVulkan) are single sessions, not a controlled benchmark and no evidence of
a leak.

- **System Driver.** The swapchain is created and every acquire and present returns `VK_SUCCESS`. After a stall of about
  15 s at startup the game presents 21 to 33 frames per second with a draw count close to PanVK's, so the game runs
  and the picture is lost on the way to the screen. BC textures are only about 2% of the uploads and no BC decode error
  is logged, so they do not explain a fully black screen. A static review of the `vulkan11` path (render-pass
  emulation, legacy barriers, push-descriptor emulation, presenter and pre-rotation) found no defect. The next step is a
  start with **Capture next start**, which samples the guest render target, the flip source, the post-processed image
  and the final swapchain image, and a start of PanVK Faux123 with `renderer = vulkan11` (below): if Faux123 turns
  black under that profile the defect is in the renderer's 1.1 path, if not the vendor driver is the likely cause.
- **JimVulkan.** It negotiates the same Vulkan 1.3 profile, the same extensions, the same swapchain (R8G8B8A8, 9 images,
  1080x2400, FIFO) and the same unsupported formats as Faux123, so the profile is not the difference. A start of each
  with **Capture next start** shows whether the guest render target already differs (driver rendering) or only the final
  image (presentation).
- **Kbase.** The status 23 stop was not recorded as a driver failure by build 686, so the next start loaded Kbase again.
  Later builds record it ([crash recovery](#crash-recovery)).

Automatic on this phone with Android 14 uses PanVK Faux123 ([device recommendations](#choosing-a-driver)); no other Mali
phone is affected.

**Comparing profiles.** The Android launcher has no Renderer row, but the game reads the same `renderer` key as the
desktop: a line `renderer = vulkan11` (or `vulkan12`, `vulkan13`) in the game's `user/dcp.ini` forces that profile.
Remove the line afterwards.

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
| `VK_EXT_vertex_attribute_divisor` | Only for instance step rates 0/1 (`AppendInput` in `vk_vertex_input_state.h`) | Feasible and narrow: divisor 1 needs no extension; other divisors can be computed in the fetch shader from the instance index. Whether the game uses step rates other than 1 must be traced first. |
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
