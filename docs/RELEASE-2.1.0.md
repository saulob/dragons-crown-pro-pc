# Dragon's Crown Pro PC v2.1.0

**In preparation.** Not released yet.

## Highlights (Android)

- **A launcher made for phones**: it now works upright as well as sideways, with larger text that follows the system
  font size, finger-sized controls and darker solid panels. Held upright, a bar at the bottom has **Home**, **Play**,
  **Settings** (Display, Graphics, Gameplay, Controls) and **More** (every other page and Quit), above **Save** and
  **PLAY**. Sideways, the sidebar stays. The game is still landscape.
- **Popups that close**: a close button that stays in the corner while the text scrolls, a tap outside, Android Back,
  gamepad B or Escape. Questions that change or delete something still need their answer.
- **Built-in Vulkan GPU drivers**: Turnip (Mesa) 26.3.1, Turnip Legacy (Mesa) 26.3.1, Turnip faux123 1.3.1, and the
  experimental Stable Turnip v2 (Mesa 26.2.3), PanVK faux123 2.0.0, PanVK JimVulkan r10 and PanVK Kbase 26.3.1. No
  additional downloads, no root.
- **Stable Turnip v2 and GPU memory mode**: an experimental community Turnip for newer Adreno GPUs (Android 14 or newer),
  chosen by hand and marked as suggested on Adreno 830, where the app asks it to render with SYSMEM. **GPU Memory Mode**
  (Automatic, GMEM, SYSMEM) is listed below the driver selection for a selected built-in Turnip. One player reported that this driver with SYSMEM
  removed the broken translucent layers of [Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84) on a Galaxy Z Fold 7; it is not confirmed with this release
  yet.
- **Turnip on Android 11 to 13**: Turnip Legacy (Mesa) for Adreno 6xx and 7xx. On Android 14 and newer it is also the
  automatic fallback when Turnip (Mesa) failed at an earlier start.
- **GPU model compatibility**: each driver's details show whether its upstream lists your GPU (Adreno generation from the chip
  id, Mali model from the Vulkan driver of the last start), mark the rest as compatibility unknown, and drivers that
  cannot run are listed with the reason (GPU family, Adreno generation, Midgard Mali, Android API, page size).
- **One shader and pipeline cache per driver**: keyed on the loaded driver, its version and library SHA-256 and the
  GPU's Vulkan identity, so no driver opens another's cache.
- **GPU Driver section**, first on the Display page: automatic selection, manual choice and **Import Driver**, with a
  shortcut to it on the Play page. The **i** button holds the driver list with its technical details and removal,
  failure recovery, the last start's picture mark, graphics diagnostics and the explanations.
- **Imported drivers** are listed under short names taken from their own metadata; the full name stays in the details.
- **Driver crash recovery**: a driver that fails before the first frame is skipped at the next start, your choice is kept
  and **Retry** tries it again.

- **Install the game on an SD card**: Install Game asks where the game files go (internal storage, a microSD card or
  another removable volume) and shows the space each one has and needs. **Move Game Installation** moves an installed
  game between them without the package, verifying every file before the old copy is removed. Saves and settings always
  stay on internal storage. A new location becomes active only once the game is installed there and checked, so a
  cancelled or failed install keeps the previous one. With the card removed, the launcher shows **Game storage
  unavailable** with Retry and Change Location (install again elsewhere; the card's copy is kept and can be removed when
  it is back). See [ANDROID_STORAGE.md](ANDROID_STORAGE.md#game-storage-choosing-where-the-game-is-installed-210).
- **On-screen Controller: Off or On**: On by default, on the launcher's **Controls** page and in the game menu, and it
  stays on with a physical controller connected. The **Auto** choice of 2.0.0, which could hide the virtual controls,
  is gone and becomes On; Off stays Off.
- **Show Settings Button: Off or On**: On by default, on the launcher's **Controls** page and in the game menu. Off removes
  the menu button at the top of the game screen and its touch area; Android Back still opens the game menu, L3 + R3
  opens Options on a controller, and the launcher turns the button on again. The game screen also hides the system bars
  again after dialogs, rotation, returning to the app and controller changes, and notes in the log when a bar stays visible.

## Highlights (all platforms)

- **Online page**: the **Settings**, **Friends** and **Lobby** tabs sit right under the title; Settings starts with
  Character Integrity, and the player lists scroll with the page. With Online play Off, Friends and Lobby show a card
  with a **Go to Online** button. Home's **ONLINE LOBBY** opens the Lobby tab.

On Android, a heart button at the top of the launcher opens GitHub Sponsors.

See [ANDROID_VULKAN.md](ANDROID_VULKAN.md#drivers) for the catalog, selection rules, compatibility and troubleshooting.

## Compatibility

- The app still requires Android 11 (API 30) or newer on ARM64 with a 4 KiB-page kernel: its CPU translator (FEXCore)
  stops at startup on 16 KiB pages, whatever driver is chosen. Each driver has its own minimum API; PanVK JimVulkan
  needs Android 12.
- Drivers and page size, separately from the app: six drivers load on 4 KiB and 16 KiB pages; PanVK faux123 only on
  4 KiB pages.
- **Tested on one Mali phone** (Realme 10, Mali-G57): PanVK Faux123 2.0.0 runs with a correct picture at about 21 FPS;
  the phone's own driver shows a black screen, PanVK JimVulkan r10 a corrupted picture and PanVK Kbase 26.3.1 stops at
  startup. On that phone with Android 14, Automatic uses PanVK Faux123; every other phone keeps the default order. The
  black screen and the corruption have no established cause yet.
- A fatal GPU error before the first frame now marks the driver as failed, so the next start recovers; closing the game
  or a kill by the system does not. **Last game start** under the **i** button lets you mark that start's picture as
  correct or as a problem, because a first frame does not prove a correct picture.
  No other bundled driver is validated with this game on a device yet; the GPU list of each driver comes from its
  package.
- A 2.0.0 driver choice is kept: an imported Turnip stays selected, a Turnip choice without an import becomes the bundled
  Turnip.

## Known limitations

- PanVK is experimental and may not meet the renderer's requirements. "Declared" means listed by the driver's upstream,
  not tested with this game.
- The Mali model is known only after the first game start (from the Vulkan driver); until then PanVK shows compatibility
  unknown.
- The first start on 2.1.0 rebuilds the Android shader cache once; caches of drivers no longer used are kept, not
  deleted.
- 16 KiB-page kernels are not supported by the app (see Compatibility).
- Game Storage on SD cards and USB drives is not validated on a device yet. FAT32 cannot hold files of 4 GB or more, and
  FAT32 and exFAT have no hard links, so installs there need more space. Game files on a card are in the app's own
  folder and are removed when the app is uninstalled.
- The seven bundled drivers take an estimated 31.2 MB of the APK, 29.3 MB more than in 2.0.0.

## Credits

Turnip builds by v3kt0r-87 and TomerGamerTV, Turnip and PanVK builds by faux123, PanVK builds by JimVulkan and
zenithblue-oss, Stable Turnip v2 by whitebelyash, Mesa and libadrenotools. dongyoupkim investigated Issue #84 and
validated that driver with SYSMEM on a Galaxy Z Fold 7. Releases, sources and licenses:
[third-party notices](../android/THIRD_PARTY_NOTICES.md#bundled-vulkan-drivers).
