# Dragon's Crown Pro PC v1.7.0

## Introduction

v1.7.0 adds AI Companion Cooking and Advanced Camera, includes `recomplauncher.json` in the Windows release, and fixes an online ally recruitment crash, a Damage Multiplier boss problem, a European executable variant and a Vulkan tessellation problem.

**No game files are included.** You need your own legally obtained Dragon's Crown Pro PS4 package from a supported build.

## Highlights

**After 13 years, your AI companions can finally cook in Dragon's Crown!**

- **AI Companion Cooking.** At an offline Cooking Camp, AI companions choose ingredients, cook, season, stir, serve and eat, each with its own cook. Off by default.
- **Advanced Camera.** Choose a camera mode and a fixed zoom for the gameplay view.
- **RecompLauncher on Windows.** The Windows ZIP now includes the RecompLauncher manifest, as the Linux AppImage already did.

## New Features

### AI Companion Cooking

Up to three AI companions can cook alongside you at a Cooking Camp. Each companion gets a random cook for that camp, from six personalities:

- **Traditional Cook** balances dishes and serves companions first.
- **Host Helper** looks after you first and never forces you to eat or waits for your plate.
- **Multitasking Cook** keeps several dishes going when there is spare cookware.
- **Gourmet Cook** goes for the best dishes the table offers, with up to three seasonings. One companion in every camp is always the Gourmet Cook.
- **Party Support** serves whoever has eaten the least.
- **Fast Cook** makes quick, simple dishes for the nearest free plate.

Companions use the ingredients on the table now, including native recipes and boss ingredients. They rank what is left for the party and the time remaining, season, stir, take out dishes when they are well cooked, serve a free plate and eat. Companions cook through the same cookware and cursor controls as you, and the game performs every action, score and buff.

You keep control. A companion never touches the ingredient or cookware your cursor is on, and never takes, seasons or moves your dish. If you take something a companion planned, it chooses again. You decide when to eat.

**Where to enable it:** turn on **AI Companion Cooking** on the launcher's **Gameplay** page, or in the in-game Options menu (F1), on its **Gameplay** page. The F1 change applies at once.

- **Off by default.**
- **Offline only.** Camps with a remote player seated are left to the game, and nothing from them enters Online Play or the Leaderboards.
- **Assisted results.** Food a companion served marks that session's Combat Statistics and Boss Battle results as assisted, which keeps them off the competitive boards.
- **All eight supported builds** have compatibility infrastructure. At startup, the port checks the Cooking Camp code in the build's own executable before it installs anything. Unsupported or unrecognized native mappings are refused safely: nothing is installed, the log says why and the option is not offered.

See [AI Companion Cooking](https://github.com/saulob/dragons-crown-pro-pc/blob/v1.7.0/docs/AI_COOKING.md) for details.

### Advanced Camera

- **Camera Mode**
  - **Original** (default) keeps the game's camera.
  - **Stable** smooths small camera movements and zoom changes.
  - **Follow Player** keeps the camera on your character, including online. With several players on one PC, the screen stays shared.
- **Camera Zoom**: **Dynamic** (default) keeps the game's automatic zoom. **50%**, **75%**, **85%**, **100%** and **125%** fix the world's size against the single-player view: lower values show more of the stage, higher values show characters larger.
- **Where to set it:** on the launcher's **Display** page, or live in the in-game Options menu (F1). It changes only what you see on your PC. Scripted scenes, boss introductions and one-screen places keep the game's camera, and the HUD keeps its size.
- It works with True Ultrawide.

See [Graphics](https://github.com/saulob/dragons-crown-pro-pc/blob/v1.7.0/docs/GRAPHICS.md#advanced-camera).

### RecompLauncher on Windows

The Windows ZIP includes `recomplauncher.json` next to `dragons_crown_pro.exe`, so [RecompLauncher](https://recomplauncher.com/game/dragons-crown-pro-pc) can set up the game on Windows as it already did on Linux. Standalone installations keep working unchanged.

## Improvements

- **Qualcomm Adreno diagnostics.** On Qualcomm GPUs the log keeps a short set of draw summaries, and the startup log names the host architecture, so a report can show what happens on that hardware. [Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84)
- **Vulkan pipeline cache.** The rectangle and quad correction changes the stored shaders, so existing pipeline caches are rebuilt once on the first start.
- **Portuguese (Brazil)** translations for the new camera, cooking and executable messages.

## Fixes

- **Online ally recruitment crash (**DCP-KGKAMF**).** Recruiting an ally in the Inn while an Early Story Online room was active could close the game when a local player had no seat. The game now skips that missing seat, as it skips any other player who is not a local human. Verified on USA 1.00, USA 1.01 and Japan 1.00; the other builds find the same code by signature.
- **European 1.03 executable variant (**DCP-ESFYPQ**).** A second decrypted executable of Europe 1.03 is now recognized and shown as Europe 1.03. The original registered executable is still accepted, and strict executable validation remains in place. Unrecognized executables are still refused, with a diagnostic that lists what was found.
- **Damage Multiplier on bosses ([Issue #97](https://github.com/saulob/dragons-crown-pro-pc/issues/97)).** With the Damage Multiplier enabled at any value, even 2x, the Chimera could take no damage in its final phase, which made the fight impossible to complete and could end in a "Network error. Remaking stage." message. Multiplied damage now respects the native protected HP floors of enemies, which also protects other enemies that use the same mechanism. The Kraken correction from [Issue #86](https://github.com/saulob/dragons-crown-pro-pc/issues/86) is kept. All multiplier options are unchanged.
- **Vulkan rectangle and quad rendering ([Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84)).** Generated tessellation shaders now choose the quad corners by comparing the tessellation coordinate with 0.5, instead of truncating it. This improves compatibility with GPUs that place a corner slightly below 1.0, and targets the flashing-triangle report on Qualcomm Adreno. The headless GPU tests passed locally, but the fix is not yet confirmed on the affected Adreno hardware.
- **Presentation startup stability.** The interrupt controller and the video-out buffer list are now safe for the first draw's threads.

## Validation

- **AI Companion Cooking automated validation:** 54,409 checks with zero failures, covering nine complete simulated cooking sessions across Camps A, B and C, with one, two and three companions, all six cooking personalities and the eight-build compatibility matrix. Simulated sessions are automated checks, not gameplay tests.
- **Build parity:** 8,446 checks with zero failures.
- **Focused AI Cooking validation on Windows and Linux:** five test groups passed, with zero failures, zero skipped and zero blocked.
- **Final Launcher validation:** all 17 reported test groups passed.
- **Real executables for AI Cooking:** six images were validated: USA 1.00, USA 1.01, Japan 1.00, Japan 1.02, Japan 1.03 and Asia/Hong Kong 1.00.
- **Synthetic fixtures with runtime signature validation:** Asia/Hong Kong 1.02 and Europe 1.03.
- **Gameplay:** AI Cooking was manually tested on USA 1.00.
- **Packages:** the Windows x64 and Linux x86-64 packages came from Release builds with zero compiler warnings.
- **Linux baseline:** the AppImage keeps the glibc 2.31 baseline; its highest required symbol version is `GLIBC_2.30`.
- **Not tested during packaging:** the final release executables were not launched or played, and the AppImage runtime was not tested.
- **Checksums:** both package SHA-256 checksums were verified.
- **Source commit for the final binaries:** `ea45d4b1c40ea1282eeb8587807c3df33bcbabbd`.

| Region | Supported builds |
| --- | --- |
| USA | CUSA10454 1.00, 1.01 |
| Japan | CUSA07001 1.00, 1.02, 1.03 |
| Asia / Hong Kong | CUSA10209 1.00, 1.02 |
| Europe | CUSA10487 1.03 |

## VirusTotal

The maintainer submitted the four final files below for analysis. The two executable hashes are for the files inside the final Windows ZIP.

VirusTotal is an additional verification signal and not an absolute guarantee of safety

| File | SHA-256 | VirusTotal |
| --- | --- | --- |
| `DragonsCrownProPC-v1.7.0-windows-x64.zip` | `63bc04cf7c4aa22d2b0268d3ccc3125ada4269de2d3a7bc6c44c2f274b9d97f2` | [VirusTotal](https://www.virustotal.com/gui/file/63bc04cf7c4aa22d2b0268d3ccc3125ada4269de2d3a7bc6c44c2f274b9d97f2?nocache=1) |
| `DragonsCrownProPC-v1.7.0-x86_64.AppImage` | `49253034f0a435e300c758b1ea691dcedc5d7cf85de07c1093127639e7b7990d` | [VirusTotal](https://www.virustotal.com/gui/file/49253034f0a435e300c758b1ea691dcedc5d7cf85de07c1093127639e7b7990d?nocache=1) |
| `dragons_crown_pro.exe` | `5876a752669624e72050c6cd73c7ff8d315efa4602ab13b33ca36d1197e2b5b2` | [VirusTotal](https://www.virustotal.com/gui/file/5876a752669624e72050c6cd73c7ff8d315efa4602ab13b33ca36d1197e2b5b2?nocache=1) |
| `trg-updater.exe` | `14be0ce5fd107bafe73757172bb5c3563be20e7b5cb0facaaf48d921a63265c8` | [VirusTotal](https://www.virustotal.com/gui/file/14be0ce5fd107bafe73757172bb5c3563be20e7b5cb0facaaf48d921a63265c8) |

## Known Limitations

- **AI Companion Cooking** has been gameplay-tested on USA 1.00 only. Its Cooking Camp code was checked against the USA 1.00/1.01, Japan 1.00/1.02/1.03 and Asia/Hong Kong 1.00 executables. Asia/Hong Kong 1.02 and Europe 1.03 rely on synthetic coverage and runtime signature validation.
- **AI Companion Cooking is offline only.** It is not available during Online Play.
- **Ally recruitment guard:** verified against real executables for USA 1.00, USA 1.01 and Japan 1.00. For the other builds only the code signature and synthetic images were checked. If a real executable differs, the guard is not installed and the log says so.
- **Issue #84 (Adreno flashing triangles)** remains open until the reporter confirms the fix on their hardware.
- **Issue #97 (Chimera with Damage Multiplier)** was corrected and manually verified on USA 1.00 with Damage Multiplier at 100x. Reporter confirmation is pending, and not every boss and regional version was manually tested.
- **Advanced Camera:** objects the game hides outside its own view can appear late at the edges of a wider view, and a view wider than a stage's art can show its ends at 50% in some stages. Local co-op keeps one shared screen. See [Graphics](https://github.com/saulob/dragons-crown-pro-pc/blob/v1.7.0/docs/GRAPHICS.md#advanced-camera).
- **Native high refresh rate with VSync off:** starting with VSync on can still set a lower native frame ceiling for that session. [Issue #102](https://github.com/saulob/dragons-crown-pro-pc/issues/102) awaits confirmation on the affected player's hardware.
- **Competitive leaderboards:** guest combat totals may be incomplete after a host change mid-stage in parties of three or more. With an older host that sends no combat telemetry, guest results stay off the competitive Combat boards.
- **Combat totals** exclude status-effect damage over time, hits on objects and damage dealt by AI allies. Native high-refresh Boss Battle wins can count, while their fight times remain outside the timed rankings until verified.
- **Vulkan 1.1 and 1.2** were tested with the compatibility paths forced on a modern GPU. Results on older cards depend on their driver features.
- **Encrypted game packages and encrypted executables remain unsupported.**

## Downloads

### Windows 10 / 11 x64

[Download the Windows ZIP](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.7.0/DragonsCrownProPC-v1.7.0-windows-x64.zip) · [Windows SHA-256 file](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.7.0/DragonsCrownProPC-v1.7.0-windows-x64.zip.sha256)

Extract the ZIP to a writable folder and run `dragons_crown_pro.exe`.

- **Upgrading from v1.6.1:** update from the launcher as usual.
- **Upgrading from v1.6.0 or earlier:** close the launcher, then extract the v1.7.0 ZIP over your installation once, because those updaters cannot install the RecompLauncher manifest. Later updates work normally.

Your game files, saves, settings and logs are kept. You do not need to reinstall your game.
### Linux x86-64 / Steam Deck

[Download the Linux AppImage](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.7.0/DragonsCrownProPC-v1.7.0-x86_64.AppImage) · [AppImage SHA-256 file](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.7.0/DragonsCrownProPC-v1.7.0-x86_64.AppImage.sha256)

Make the AppImage executable and run it. For a first install, use the launcher's **Install game...** option with your own game package. The launcher updater preserves installed game files, saves, settings and logs. [Installation guide](https://github.com/saulob/dragons-crown-pro-pc/blob/v1.7.0/README.md#installing)

## SHA-256

| Package | SHA-256 |
| --- | --- |
| `DragonsCrownProPC-v1.7.0-windows-x64.zip` | `63bc04cf7c4aa22d2b0268d3ccc3125ada4269de2d3a7bc6c44c2f274b9d97f2` |
| `DragonsCrownProPC-v1.7.0-x86_64.AppImage` | `49253034f0a435e300c758b1ea691dcedc5d7cf85de07c1093127639e7b7990d` |

The executable hashes are in the VirusTotal table. Both downloadable checksum files use `<sha256>  <file name>`.

## Thank you

Thanks to everyone who played, tested new versions, opened Issues, sent Bug Reports, provided logs and confirmed fixes. Please keep using the Bug Report page in the game's launcher when you run into a problem.

- Thanks to [@emptytoneg](https://github.com/emptytoneg) for reporting the Chimera Damage Multiplier problem ([Issue #97](https://github.com/saulob/dragons-crown-pro-pc/issues/97)).
- Thanks to [@bluewater0121](https://github.com/bluewater0121) for the reports, logs and repeated testing on the Qualcomm Adreno problem ([Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84)).
- Thanks to [RecompLauncher](https://recomplauncher.com) for its integration.

## Full comparison

[View the complete v1.6.1 to v1.7.0 comparison](https://github.com/saulob/dragons-crown-pro-pc/compare/v1.6.1...v1.7.0)
