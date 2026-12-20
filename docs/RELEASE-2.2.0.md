# Dragon's Crown Pro PC v2.2.0

## Introduction

v2.2.0 makes the game look right on screens that are not 16:9, lets you cook without a countdown, and repairs how the
port remembers which character used a cheat. Characters that an older version left as Unknown can rank again, custom
character looks hold up in more animations and online, and newer Qualcomm Adreno GPUs get changes on Android and on
Windows.

**No game files are included.** You need your own legally obtained Dragon's Crown Pro PS4 package from a supported build.

## Highlights

- **True Aspect Ratio for 4:3, 5:4 and 16:10**: the game keeps its proportions and shows more of the stage above and
  below, instead of squeezing the picture. Handhelds, the Steam Deck and tablets use more of their screens.
- **Automatic (Match Display)**: picks the shape closest to your screen at each start.
- **Stop Cooking Timer**: cook at your own pace at the Cooking Camp.
- **AI Companion Cooking works with it**: while the countdown is stopped, your companions keep cooking too.
- **Automatic recovery for Character Integrity**: characters that were Unknown only because of an older, shared record can
  rank again, with no reset and no new characters ([details](#character-integrity-and-leaderboards)).
- **One character, one history**: saves, the Character Editor and Online agree on which character used a cheat, and
  cheats mark only the character that gained from them.
- **Tower of Mirages, Combat Statistics and Leaderboards**: results earned before a character's first save wait for that
  save instead of being lost.
- **Character Appearance fixes for all six classes**: custom colors and hidden parts hold in effects, animations, thrown
  weapons and online.
- **Camera and world indicator fixes**: health bars, names, arrows and the cursor follow the picture you actually see.
- **Adreno 830 on Android**: **Automatic** now loads Stable Turnip v2 with SYSMEM.
- **Windows Qualcomm Adreno X2-45**: a different way of feeding vertices to Vulkan.
- **Character Highlight and local co-op on Android**: every player can open Options and use their own highlight.
- **Trophy notification sound and volume** on Android.
- **Clearer problem reports**: the launcher says why a character reads Unknown, and Bug Reports carry what is needed to
  follow them.
- **A more reliable updater**: it no longer refuses an update only because the port is in a OneDrive folder.

## Gameplay improvements

### Cooking

- **Stop Cooking Timer**: on the launcher's **Gameplay** page and in the Options menu, Off by default. On, the camp's
  countdown stays where it is while everything else keeps running. Turn it off and the countdown continues from the same
  value. In the Options menu it applies at once, even during a camp.
- **AI Companion Cooking** works with it: companions no longer stop for lack of time while the countdown is stopped. They
  keep picking, cooking, seasoning and serving, and the game's usual limits come back as soon as the countdown runs again.
- **Offline only.** With Online Play on, or with a remote player at the camp, the countdown runs as usual.
- **Effect on results and Character Integrity**: the two options count as assistance only when they really help, and
  differently:
  - **Stop Cooking Timer**: a camp where the countdown was actually stopped counts as assisted, like a cheat. The party's
    characters get a permanent **Cheats Used** mark, and the Combat Statistics and Boss Battle results in progress stay off
    the competitive leaderboards. Turning the option off later does not remove the mark, and turning it on without
    stopping a countdown marks nothing.
  - **AI Companion Cooking**: once a companion has served a dish at a camp, the Combat Statistics and Boss Battle results
    in progress stay off the competitive leaderboards. It does not mark the characters themselves, so later results can
    rank. With the option on but nothing served, nothing is marked.
  - With both on, each applies by its own rule.

See [AI_COOKING.md](AI_COOKING.md#stop-cooking-timer).

### Cheats and controls

- **Cheats** mark the character that gained from them, not the whole save.
- Leaving the **L1 + R1 + Options** exit shortcut halfway no longer sends the buttons you are still holding to the game.

## Character Integrity and Leaderboards

Only a **Clean Character** ranks on the competitive leaderboards. Cheats, the gameplay values of the Character Editor and a
stopped cooking countdown mark the character that gained from them. Cosmetic, graphics and camera settings do not.

- **One character, one history**: a character saved to another DATA slot is the same character and keeps its marks, so
  Save As and copies no longer split or mix up its record. A New Game starts new characters that inherit nothing from the
  ones they replace. ([DCP-RKN2S3](https://github.com/saulob/dragons-crown-pro-pc#reporting-problems))
- **Cheats used before the first save** wait for that save and go to the right character only.
- **Results wait too**: stages (Tower of Mirages floors, Stage Clear) and Combat Statistics totals earned by a character
  that was never saved are kept on your device and sent once the game saves it. Stage results wait up to 13 days.
  ([DCP-Z3MK7H](https://github.com/saulob/dragons-crown-pro-pc#reporting-problems))
- **Reasons**: when a character shows **Unknown Character Integrity**, the launcher now says why.
- **Safer files**: the integrity file is replaced in one step, a copy of the last marks is kept beside it, and a damaged
  file is never read as clean. Restoring an older copy does not remove marks added after it.

### Automatic recovery of older records

Earlier versions recorded a cheat on the whole save when they could not tell which character used it, so characters that
had never used one could read Unknown. This continues the fix of v2.1.0 for
[DCP-N22GTM](https://github.com/saulob/dragons-crown-pro-pc#reporting-problems), which stopped new shared marks.
([DCP-RKN2S3](https://github.com/saulob/dragons-crown-pro-pc#reporting-problems) is the report behind this recovery.)

- **It is automatic.** The first start of v2.2.0 recovers those characters by itself, on your device and without a
  connection. There is no reset button, and you do not need to delete saves or create new characters.
- **Proven marks stay.** Characters with a proven cheat or Editor change stay marked, and so does anything the online
  service already recorded.
- **From now on.** Results you earn from now on can count again. Results that the service received while a character was
  Unknown were not stored in full and cannot be recovered.
- **Not universal.** Where it is truly ambiguous which character used a cheat, the character can stay Unknown.
- **Your original file is kept** as a backup next to the new one.

Details are in [ONLINE.md](ONLINE.md#character-integrity).

## Graphics and Display

### All platforms

- **True Aspect Ratio**: on the launcher's **Display** page and in the in-game Options menu (**F1**, or **L3 + R3**),
  shown when the shape in use is 16:10, 4:3 or 5:4. The view keeps the width of 16:9 and is about 1.11 times taller at
  16:10, 1.33 times at 4:3 and 1.42 times at 5:4. The HUD keeps its size and places. It is Off by default and applies the
  next time the game starts.
- **Automatic (Match Display)**: the first choice in **Aspect Ratio**. It follows the monitor you selected, or the screen
  in landscape on Android, and falls back to 16:9 when no display is known. With it, True Aspect Ratio starts On for 16:10,
  4:3 and 5:4 until you choose otherwise. **16:9 Original is still the default**, and the settings you saved are kept.
- 16:9, 21:9 and 32:9 are drawn as before, and **True Ultrawide** keeps its own setting.
- **World indicators** (health bars, names, prompts, arrows and the cursor) are placed through the picture on screen with
  Advanced Camera, Camera Zoom, True Ultrawide and True Aspect Ratio, for the misplaced indicators reported in
  [Issue #105](https://github.com/saulob/dragons-crown-pro-pc/issues/105). The mouse, the trackpad, touch and the hand
  pointer use the same conversion.
- **Reset settings** puts True Aspect Ratio back to its default for the chosen Aspect Ratio.

These options change only what is drawn on your device. The game's own camera, movement limits and online play stay the
same, and they do not affect the leaderboards.

### Windows

- **Qualcomm Adreno X2-45**: with Vulkan, the port now builds each pipeline with its own vertex layout on this GPU, to
  address the flashing triangles reported in [Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84). It
  uses a pipeline cache of its own, rebuilt at the first start. Every other graphics card keeps the previous path.

## Character Appearance

For [Issue #107](https://github.com/saulob/dragons-crown-pro-pc/issues/107), covering the Amazon, Fighter, Dwarf, Elf,
Wizard and Sorceress:

- Custom colors and hidden parts also apply to effects drawn from the character itself, such as the Wizard's and the
  Sorceress's Teleport, and to the Fighter's motion blurs, in more of each class's animations.
- The default weapons of the Fighter, the Amazon and the Dwarf keep your colors while thrown, picked up again or lying on
  the ground.
- Looks stay the same online, including after the weapon's owner leaves the room.

The prepared character textures are rebuilt once after the update.

## Android improvements

- **Adreno 830 on Android 14 or newer**: with **GPU Driver** on **Automatic**, the app loads the bundled **Stable Turnip
  v2** and renders with SYSMEM, to address the flashing triangles of
  [Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84). If the driver fails to start, the next start uses
  the phone's own driver until you press **Retry**, and **System Driver** is always available by hand.
- Other GPUs keep the driver they had before, and a driver you chose yourself is never changed.
- **Automatic (Match Display)** and True Aspect Ratio suit 4:3 and 16:10 handhelds and tablets.
- **Local co-op**: every player's controller can open Options with **L3 + R3** and toggle its own Character Highlight, as
  on Windows and Linux. While a menu is open, the game no longer receives the other players' input.
- **Trophy notifications** now play their sound, with the **Notification Sound** and **Notification Volume** settings and
  your own `trophy_sound.wav`.
- **Character Highlight** also outlines characters that use custom colors or hidden parts.
- **Detailed logging** turned Off now discards the log of a session that ended normally.

## Bug fixes

- Leaderboards and Character Integrity: Save As, character copies and different DATA slots no longer give one character
  two histories ([DCP-RKN2S3](https://github.com/saulob/dragons-crown-pro-pc#reporting-problems)).
- Tower of Mirages stages and Combat Statistics of a character not yet saved are kept until the save names it, instead of
  staying unidentified ([DCP-Z3MK7H](https://github.com/saulob/dragons-crown-pro-pc#reporting-problems)).
- Characters left Unknown by an older shared cheat record can rank again; see the recovery above.
- World indicators, the cursor and the hand pointer line up with the picture with Advanced Camera, Camera Zoom, True
  Ultrawide and True Aspect Ratio ([Issue #105](https://github.com/saulob/dragons-crown-pro-pc/issues/105)).
- Custom colors and hidden parts in Teleport, motion blurs and thrown weapons
  ([Issue #107](https://github.com/saulob/dragons-crown-pro-pc/issues/107)).
- Flashing triangles on Adreno GPUs: Android Adreno 830 and Windows Adreno X2-45
  ([Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84)).
- The launcher's updater tells links from ordinary cloud folders, so future updates are not refused only because the
  port is in a OneDrive or similar folder.

For problems of your own, see [Reporting problems](https://github.com/saulob/dragons-crown-pro-pc#reporting-problems).

## Compatibility

- **Platforms**: Windows 10 or 11 x64, Linux x86-64 (including the Steam Deck) with glibc 2.31 or newer, and Android 11 or
  newer on ARM64 with a 4 KiB-page kernel. These requirements are unchanged.
- **Game builds**: the same eight as v2.1.0. True Aspect Ratio and Stop Cooking Timer are offered on all of them. Asia and
  Hong Kong 1.02 and Europe 1.03 are found by signature when the game starts, because no local copy was available to check
  them against. Automated checks cover all eight builds; hands-on play testing does not, so see the limitations below.
- **Online**: v2.2.0 uses the same online service and protocol as v2.1.0, so the two versions can play together. Aspect
  ratio, camera and cooking settings are never sent to other players.
- **Saves and settings** are kept.
- **Going back to v2.1.0**: saves and settings still work. An integrity file with recovered or undecided records is in a
  newer format that v2.1.0 reads as Unknown; it is read normally again after you return to v2.2.0.
- **No original game file is included.**

## Installation and Updating

See the [README](../README.md#installing). In short:

- **Windows:** use the launcher's updater, or extract the ZIP over your installation. If the port is inside a OneDrive or
  similar cloud folder, v2.1.0 refuses to update itself: close it and extract the ZIP by hand this once. Later updates
  work from the launcher.
- **Linux and Steam Deck:** use the launcher's updater, or replace the AppImage, make it executable and run it.
- **Android:** install the APK over v2.1.0. It is signed with the same certificate as earlier releases, so it updates in
  place.

Your game files, saves, settings and logs are kept when you update.

## Known limitations

- **[Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84)**: both changes are based on reports and
  screenshots and have not been confirmed with this release on an Adreno 830 phone or an Adreno X2-45 PC. Reports on
  other Adreno GPUs, such as DCP-PGWAAY and DCP-R3ULCY on Adreno 830 handhelds, remain open. Feedback is welcome.
- **[Issue #105](https://github.com/saulob/dragons-crown-pro-pc/issues/105)**: indicators can trail the picture by one
  frame during a fast camera move. Other players' hand pointers online are placed for their own 16:9 view.
- **[Issue #107](https://github.com/saulob/dragons-crown-pro-pc/issues/107)**: reports on remaining color and hidden-part
  cases are welcome; the Dwarf's cape had limitations in v2.0.0 and has not been rechecked with every class and animation.
- **True Aspect Ratio**: where a stage has no art for the extra rows they are black, most often in low corridors at 4:3 and
  5:4. Objects can appear or vanish inside those rows, because the game still decides by its own view. The title, menus,
  the Inn, the shops, the maps, story scenes and the credits keep their whole 16:9 picture with black bars.
- **Character Integrity**: recovery is not universal. Truly ambiguous characters can stay Unknown, and results the online
  service received while a character was Unknown cannot be recovered.
- **AI Companion Cooking and Stop Cooking Timer**: real play was checked on USA 1.00 only. They do not cover camps with a
  remote player.
- **Hands-on testing**: automated checks cover all eight builds on Windows and Linux, but real play and real devices were
  not tested on every build, platform and GPU.
- **Linux and Android** remain experimental, as do the OpenGL and Direct3D 11 renderers.

## Credits

[whitebelyash](https://github.com/whitebelyash) for Stable Turnip v2, built from [Mesa](https://www.mesa3d.org/).
[dongyoupkim](https://github.com/dongyoupkim) for investigating Issue #84 and testing that driver with SYSMEM on a Galaxy
Z Fold 7. shadPS4 for the video core, FEXCore for the Android CPU translation and libadrenotools for loading the Android
drivers. Releases, sources and licenses: [third-party notices](../android/THIRD_PARTY_NOTICES.md#bundled-vulkan-drivers).

## Downloads

| File | Platform |
| --- | --- |
| `DragonsCrownProPC-v2.2.0-windows-x64.zip` | Windows 10 / 11 x64 |
| `DragonsCrownProPC-v2.2.0-x86_64.AppImage` | Linux x86-64 / Steam Deck |
| `DragonsCrownProPC-v2.2.0-android-arm64.apk` | Android ARM64 |

## SHA-256 and VirusTotal

The maintainer submitted the three files below to VirusTotal. Open each report for its current result.

VirusTotal is an additional verification signal and not an absolute guarantee of safety.

| File | SHA-256 | VirusTotal |
| --- | --- | --- |
| `DragonsCrownProPC-v2.2.0-windows-x64.zip` | `6c03e70b39652f698499fc6896b185074806dea259cc1e9446520eea21b3bbb2` | [VirusTotal](https://www.virustotal.com/gui/file/6c03e70b39652f698499fc6896b185074806dea259cc1e9446520eea21b3bbb2?nocache=1) |
| `DragonsCrownProPC-v2.2.0-x86_64.AppImage` | `db3395dad295f00cf2074af5a3bd51ee627e029e4c820c778ad99db7a9b3ca16` | [VirusTotal](https://www.virustotal.com/gui/file/db3395dad295f00cf2074af5a3bd51ee627e029e4c820c778ad99db7a9b3ca16?nocache=1) |
| `DragonsCrownProPC-v2.2.0-android-arm64.apk` | `f19cc781de162f5f1477b982377b75f313d15c954c393cdbda8b48576f3accd8` | [VirusTotal](https://www.virustotal.com/gui/file/f19cc781de162f5f1477b982377b75f313d15c954c393cdbda8b48576f3accd8?nocache=1) |

## Thank you

Thanks to everyone who played, tested new versions, opened Issues, sent Bug Reports, shared logs and helped confirm
fixes, in particular the reporters behind Issue #84, Issue #105 and Issue #107 and the Bug Reports above. Please keep using
the Bug Report page in the game's launcher when you run into a problem.

## Full comparison

[View the complete v2.1.0 to v2.2.0 comparison](https://github.com/saulob/dragons-crown-pro-pc/compare/v2.1.0...v2.2.0)
