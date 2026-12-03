# Dragon's Crown Pro PC v1.7.0

v1.7.0 adds AI Companion Cooking and Advanced Camera, includes the RecompLauncher manifest in the Windows release, and fixes an online crash, a Damage Multiplier boss problem, a European executable variant and a Vulkan tessellation problem.

**No game files are included.** You need your own legally obtained Dragon's Crown Pro PS4 package from a supported build.

## Highlights

- **AI Companion Cooking.** At an offline Cooking Camp, AI companions pick ingredients, cook, season, stir, serve and eat through their own cursors. Six cooking personalities, always including one Gourmet Cook. Off by default.
- **Advanced Camera.** Choose a camera mode and a fixed zoom for the gameplay view.
- **RecompLauncher on Windows.** The Windows ZIP now carries the RecompLauncher manifest, as the Linux AppImage already did.

## New Features

### AI Companion Cooking

Turn on **AI Companion Cooking** on the launcher's **Gameplay** page, or in the F1 Options menu (it applies at once). At a Cooking Camp with CPU companions, each companion gets a different cook for that camp:

- **Traditional Cook**, **Host Helper**, **Multitasking Cook**, **Gourmet Cook**, **Party Support** and **Fast Cook**. Every camp has exactly one Gourmet Cook.

Companions use the ingredients that are on the table, rank them for the party and the time left, season, stir, lift dishes while they are well cooked, serve a free plate and eat. The game itself performs every action, score and buff. You keep control: companions leave the ingredient or cookware your cursor is on, and your dish alone.

- Offline only. It is not available during Online Play.
- Available on all eight supported builds. At startup the port finds and checks the camp code in the build's own executable; if a check fails, nothing is installed and the log says why.
- Food a companion served marks that session's Combat Statistics and Boss Battle results as assisted.

See [AI Companion Cooking](AI_COOKING.md).

### Advanced Camera

- **Camera Mode**: Original (default), Stable or Follow Player. Stable smooths small camera movements and zoom changes. Follow Player keeps the camera on the character you control, also online; each player chooses their own.
- **Camera Zoom**: Dynamic (default), 50%, 75%, 85%, 100% or 125%.
- Set in the launcher or live in the F1 Options menu. It only changes what you see on your PC. Scripted scenes, boss introductions and one-screen places keep the game's camera, and the HUD keeps its size. It works with True Ultrawide.

### RecompLauncher

The Windows ZIP includes `recomplauncher.json` next to `dragons_crown_pro.exe`. If you update from v1.6.0 or earlier, extract the v1.7.0 ZIP over your installation once, because those updaters cannot install the manifest. Later updates work normally.

## Fixes and Improvements

- **Online ally recruitment crash (DCP-KGKAMF).** Recruiting an ally in the Inn while an Early Story Online room was active could close the game when a local player had no seat. The game now skips that missing seat as it skips any other player that is not a local human. Verified on USA 1.00, USA 1.01 and Japan 1.00 executables; the other builds find the same code by signature.
- **Europe 1.03 executable variant (DCP-ESFYPQ).** A second decrypted executable of Europe 1.03 is recognized and shown as Europe 1.03. The original registered executable stays accepted. Unrecognized executables are still refused, with a diagnostic that lists what was found.
- **Damage Multiplier on bosses (Issue #97).** The Chimera no longer gets stuck between phases with a high Damage Multiplier and Infinite Health, which ended in a "Network error. Remaking stage." message. The Kraken fix from Issue #86 is kept. All multiplier options are unchanged.
- **Vulkan rect and quad tessellation (Issue #84).** The generated tessellation shaders now pick the quad corners by comparing the tessellation coordinate with 0.5 instead of truncating it. This is a compatibility improvement for GPUs that place a corner slightly below 1.0; it passed the headless GPU tests on an NVIDIA GPU. It has not been confirmed on the reporter's Qualcomm Adreno hardware, so Issue #84 stays open. Stored pipelines are rebuilt once. On Qualcomm GPUs the log keeps a short set of draw summaries, and the startup log names the host architecture, so a report can show what happens on that hardware.
- **Presentation startup stability.** The interrupt controller and the video-out buffer list are now safe for the first draw's threads.
- **Portuguese (Brazil)** translations for the new options and messages.

## Supported builds

| Region | Supported builds |
| --- | --- |
| USA | CUSA10454 1.00, 1.01 |
| Japan | CUSA07001 1.00, 1.02, 1.03 |
| Asia / Hong Kong | CUSA10209 1.00, 1.02 |
| Europe | CUSA10487 1.03 |

## Known Limitations

- AI Companion Cooking has been played on USA 1.00 only. Its sites were checked against the USA 1.00/1.01, Japan 1.00/1.02/1.03 and Asia/Hong Kong 1.00 executables; Asia/Hong Kong 1.02 and Europe 1.03 are only found and verified at startup.
- Issue #84 (Adreno flashing) awaits confirmation on the reporter's hardware.
- The online ally recruitment guard was verified against real executables for USA 1.00, USA 1.01 and Japan 1.00. For the other builds only the code signature and synthetic images were checked; if a real executable differs, the guard is not installed and the log says so.
- Advanced Camera: objects the game hides outside its own view can appear late at the edges of a wider view, and a view wider than a stage's art can show its ends at 50% in some stages. Local co-op keeps one shared screen. See [Graphics](GRAPHICS.md#advanced-camera).

## Downloads

### Windows 10 / 11 x64

[Download the Windows ZIP](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.7.0/DragonsCrownProPC-v1.7.0-windows-x64.zip)

Extract the ZIP to a writable folder and run `dragons_crown_pro.exe`, or update from the launcher.

### Linux x86-64 / Steam Deck

[Download the Linux AppImage](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.7.0/DragonsCrownProPC-v1.7.0-x86_64.AppImage)

Make the AppImage executable and run it. The launcher updater preserves installed game files, saves, settings and logs.

## Full comparison

[View the complete v1.6.1 to v1.7.0 comparison](https://github.com/saulob/dragons-crown-pro-pc/compare/v1.6.1...v1.7.0)
