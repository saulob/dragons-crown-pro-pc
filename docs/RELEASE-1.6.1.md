# Dragon's Crown Pro PC v1.6.1

v1.6.1 is a maintenance release. It adds RecompLauncher support, safer game installation and version management, recognition of more equivalent copies of supported executables and steadier native high-refresh rendering with VSync off.

**No game files are included.** You need your own legally obtained Dragon's Crown Pro PS4 package from a supported build.

## Highlights

- **Manage your installed game versions.** Install a base game or an update from a PKG file or an extracted folder, switch between installed versions and remove one without touching your saves or settings.
- **Safer installation.** Interrupted installations and removals recover on the next start, and game files cannot be changed while the game is running or another installation is in progress.
- **RecompLauncher support.** The Linux AppImage carries the RecompLauncher manifest. The Windows release updates normally and adds it in a later release.

## New Features

### RecompLauncher

[RecompLauncher](https://recomplauncher.com/game/dragons-crown-pro-pc) can install your PS4 package or extracted game folder, plus an optional matching update, into its own managed folders. It then starts the game directly or opens the native launcher, and keeps settings, saves and logs in its own data folder. It works on Windows and Linux, including Steam Deck, and the existing standalone installations keep working unchanged.

**Windows rollout.** v1.6.1 is a bridge release. The Windows ZIP intentionally does not include `recomplauncher.json`, because the updater in v1.6.0 and earlier rejects archives that contain it. The v1.6.1 updater accepts the file, so a later Windows release can include it. Until then, RecompLauncher setup for Windows is not available from this release. The actual v1.6.1 ZIP was installed by the published v1.6.0 updater in an isolated test installation, and the settings, saves, game files and logs were kept. You do not need to reinstall your game. Standalone players who skip this release should extract a later ZIP over their installation with the launcher closed.

**Linux.** The AppImage includes the manifest and keeps its user data outside the read-only AppImage.

### Installed versions

The Play page lists every installed version. You can switch the active version, or remove an individual version. A base version that an installed update needs cannot be removed first. If you remove the active version, the launcher activates another valid installed version, or returns to **Install game** when none remains.

## Improvements

- **Installing and updating.** The launcher explains when a package is a base game, an update for another version, older than the installed update or already part of a complete package. Updates from a PKG or an extracted folder are supported, and an update for another region is rejected before anything is installed.
- **Interrupted operations.** An installation or removal that was interrupted is finished or rolled back the next time you start, keeping your previous working version.
- **Protection while installing.** Installing, switching and removing versions are refused while the game is running, and only one installation change can run at a time, whether it comes from the launcher or from RecompLauncher setup.
- **Storage setups.** Game folders reached through a symlinked parent folder, such as storage linked to an SD card on Steam Deck, are accepted.
- **Retail disc dump compatibility.** A decrypted executable with a different outer container, such as a plaintext PS4 SELF or a decrypted ELF, is recognized when its execution-relevant contents match a supported build exactly. The exact SHA-256 check still runs first. [Issue #101](https://github.com/saulob/dragons-crown-pro-pc/issues/101)
- **Native high refresh rate with VSync off.** The number of native frames per game tick now adapts to what your system sustains, steps down under heavy load and recovers after temporary stalls. This reduces unnecessary fallback to fewer frames. Game speed, animation and simulation stay at the original rate, and results depend on your hardware. [Issue #102](https://github.com/saulob/dragons-crown-pro-pc/issues/102) · **DCP-C4UGM5**
- **Frame timing diagnostics.** The log now separates requested, adaptive and actual native frames.
- **Portuguese (Brazil)** translations for the new installation and version messages.

## Fixes

- Prevented a first installation interrupted between its two final steps from leaving a game without its boot image.
- Removed per-frame disk reads from the Play page version list and the file hashing from the removal confirmation preview, so the launcher stays responsive with several versions installed.

## Validation

- The affected regression groups passed on Windows and Linux: installation and version management, the headless command interface, RecompLauncher, supported-build parity and native high refresh rate.
- RecompLauncher setup, the updater and the manifest were tested on both platforms.
- The supported-build parity suite passed **12,068 checks per platform**. Six original executables were inspected for executable identity. Three builds had local boot images for real-image feature checks, and the remaining builds passed the applicable synthetic contracts, which are not gameplay tests.
- The Windows x64 and Linux x86-64 packages came from fresh Release builds with zero compiler warnings on both platforms. The package audits and the SHA-256 checksums were verified.
- The AppImage keeps the glibc 2.31 baseline; its highest required symbol version is `GLIBC_2.30`.
- Character Integrity and the existing online functionality are preserved.
- The final release executables were not launched or played as part of this validation.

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
| `DragonsCrownProPC-v1.6.1-windows-x64.zip` | `a633befd17720e6ad5fd0d078b1156b11d3553bc3550337ff753df4c3bb743e8` | [VirusTotal](https://www.virustotal.com/gui/file/a633befd17720e6ad5fd0d078b1156b11d3553bc3550337ff753df4c3bb743e8?nocache=1) |
| `DragonsCrownProPC-v1.6.1-x86_64.AppImage` | `730d1b514fb7c7d6013cb80d0cbb6676d982eb5e1528c6931f1726850281902d` | [VirusTotal](https://www.virustotal.com/gui/file/730d1b514fb7c7d6013cb80d0cbb6676d982eb5e1528c6931f1726850281902d?nocache=1) |
| `dragons_crown_pro.exe` | `a51b213e4207c316068141abc53c59003446f9b439406825407fc05a6a6c7136` | [VirusTotal](https://www.virustotal.com/gui/file/a51b213e4207c316068141abc53c59003446f9b439406825407fc05a6a6c7136?nocache=1) |
| `trg-updater.exe` | `30cf3c751c25ad8ceb3783c5f1ac46239e123560279568ce72440974dbead90c` | [VirusTotal](https://www.virustotal.com/gui/file/30cf3c751c25ad8ceb3783c5f1ac46239e123560279568ce72440974dbead90c?nocache=1) |

## Known Limitations

- Issue #101 awaits confirmation with the reporter's retail disc dump. Equivalent-executable recognition covers CUSA10454 1.00 and 1.01, CUSA07001 1.00, 1.02 and 1.03, and CUSA10209 1.00. CUSA10209 1.02 and CUSA10487 1.03 still need an exact SHA-256 match, and encrypted packages and encrypted executables remain unsupported. It does not cover every possible disc dump.
- Issue #102 awaits confirmation on the affected player's hardware. Starting with VSync on can still set a lower native frame ceiling for that session.
- Windows RecompLauncher setup needs a later release, as explained above.
- Guest combat totals may be incomplete after a host change mid-stage in parties of three or more. With an older host that sends no combat telemetry, guest results stay off the competitive Combat boards.
- Status-effect damage over time, hits on objects and damage dealt by AI allies are outside the combat totals. Native high-refresh Boss Battle wins can count, while their fight times remain outside the timed rankings until verified.
- Vulkan 1.1 and 1.2 were tested with the compatibility paths forced on a modern GPU. Results on older cards depend on their driver features. The Adreno flashing report and the Chimera Damage Multiplier report remain open. [Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84) · [Issue #97](https://github.com/saulob/dragons-crown-pro-pc/issues/97)

## Downloads

### Windows 10 / 11 x64

[Download the Windows ZIP](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.6.1/DragonsCrownProPC-v1.6.1-windows-x64.zip) · [Windows SHA-256 file](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.6.1/DragonsCrownProPC-v1.6.1-windows-x64.zip.sha256)

Extract the ZIP to a writable folder and run `dragons_crown_pro.exe`, or update from the launcher.

### Linux x86-64 / Steam Deck

[Download the Linux AppImage](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.6.1/DragonsCrownProPC-v1.6.1-x86_64.AppImage) · [AppImage SHA-256 file](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.6.1/DragonsCrownProPC-v1.6.1-x86_64.AppImage.sha256)

Make the AppImage executable and run it. For a first install, use the launcher's **Install game...** option with your own game package. The launcher updater preserves installed game files, saves, settings and logs. [Installation guide](https://github.com/saulob/dragons-crown-pro-pc/blob/v1.6.1/README.md#installing)

## SHA-256

| Package | SHA-256 |
| --- | --- |
| `DragonsCrownProPC-v1.6.1-windows-x64.zip` | `a633befd17720e6ad5fd0d078b1156b11d3553bc3550337ff753df4c3bb743e8` |
| `DragonsCrownProPC-v1.6.1-x86_64.AppImage` | `730d1b514fb7c7d6013cb80d0cbb6676d982eb5e1528c6931f1726850281902d` |

The executable hashes are in the VirusTotal table. Both downloadable checksum files use `<sha256>  <file name>`.

## Thank you

Thanks to everyone who played, tested, opened Issues and sent Bug Reports. Thanks to [@JaeBoz](https://github.com/JaeBoz) for reporting the retail disc dump problem and to [@abi-21](https://github.com/abi-21) for reporting the frame drops with VSync off. Thanks to [RecompLauncher](https://recomplauncher.com) for making recompiled games easier to install and start. If you run into a problem, please use the Bug Report page in the game's launcher. [Issue #101](https://github.com/saulob/dragons-crown-pro-pc/issues/101) · [Issue #102](https://github.com/saulob/dragons-crown-pro-pc/issues/102)

## Full comparison

[View the complete v1.6.0 to v1.6.1 comparison](https://github.com/saulob/dragons-crown-pro-pc/compare/v1.6.0...v1.6.1)
