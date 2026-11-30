# Dragon's Crown Pro PC v1.6.0

v1.6.0 introduces online Leaderboards and per-character Combat Statistics. It also adds in-game trophy notifications, a new Wizard hood style, native high-refresh rendering and experimental Vulkan compatibility profiles.

**No game files are included.** You need your own legally obtained Dragon's Crown Pro PS4 package from a supported build.

## Highlights

- **Compete with your own characters.** Compare campaign progress, combat performance, trophy records and Boss Battle results. See your local totals alongside your competitive records in **My Records**.
- **Keep each character's history separate.** A rename or cosmetic change keeps the same record. Gameplay edits affect the character or shared resource involved, and previously earned eligible records are kept.

## New Features

### Online Leaderboards

Open **Leaderboards** just below **Online** in the launcher. The **Players** tab shows Stages Cleared, Stages Played, Highest Level and Gold Held, plus each player's Favorite Class. **Characters** ranks individual characters by their highest eligible level. **Trophies** includes Top Trophy Hunters, Clean Trophy Unlocks and community rarity based on shared collections. **Combat**, **Boss Battle**, **Community** and **My Records** round out the page.

Boards offer All Time and, where supported, weekly and monthly standings, with class, difficulty and Friends filters depending on the board. Search by Online name or, on the Characters board, by character name. **Show Me** finds your position, and the top three places have medals.

Participation is voluntary. Publishing requires Online Play, Leaderboard Participation and confirmation of the Leaderboards notice. Eligible results, character snapshots and trophy collections sync automatically. Turning participation off hides your public entries and keeps your records for when you return.

### Combat Statistics

Track **Total Damage**, **Highest Hit**, **Enemies Defeated**, **Critical Hits** and **Damage Taken** for each character in campaign stages, solo, in local co-op or online. Damage is based on HP actually lost. Cleared, lost and abandoned stages can all contribute combat totals. A clear or Boss Battle win still requires the corresponding result.

Periodic checkpoints let the next start recover eligible combat progress after an unexpected exit. A result recovered or retried is counted once.

### Character Integrity

The Editor and records show **Clean Character**, **Cheats Used**, **Editor Used**, **Cheats & Editor Used** or **Unknown Character Integrity**. Persistent IDs distinguish characters in the same save. Renaming, appearance changes and Wizard Hood Style keep eligibility. Gameplay edits and cheat use can make new results ineligible. Edits to shared gold affect **Gold Held**, which ranks a current eligible balance. The shared trophy collection has its own rules.

You can keep using the Editors and cheats in local play. Online room access follows the service's clean-play policy. Competitive boards apply their own eligibility checks even when a room allows edited characters. Integrity is reported by the official client and can be tampered with.

### Trophy Notifications and Wizard Hood Style

- **Trophy Notifications** show an animated card with a chime during play. Set the position, duration, size, sound and volume in the launcher or the F1 menu. Preview each grade without unlocking anything. Earlier trophy unlocks can sync to the collection board when you participate.
- **Wizard Hood Style** offers **Original** and **Up** in the Appearance Editor. The raised hood has its own sprites and animations and follows the available colors. It is a cosmetic change.

## Improvements

- **Boss Battle** records individual solo and multiplayer attempts, including wins, losses, abandoned fights and fight times. The competitive boards cover Most Bosses Defeated, Fastest Boss Kill, Boss Mastery and Fight All, with fastest clear, clears and best progress. Result tracking is more reliable across room transitions and reconnects.
- **Graphics** adds Native 120 FPS and higher native rendering on supported setups, with extra draws and interpolation while game speed stays at 60. **Auto** selects the highest supported Vulkan profile. The experimental Vulkan 1.1 and 1.2 profiles still require specific driver features.
- **Editor and launcher** add contextual eligibility warnings, recoverable appearance settings and more reliable ownership of looks and stat overrides. Character and Inventory Editor changes show which character or shared resource is affected before you apply them. The launcher has new dragon treasure artwork, and logs include a Build ID to identify the exact executable.
- **Online multiplayer** keeps Friends, Presence, direct connections and relay fallback. Compatible older clients can still play. Individual guest combat results require a host that sends the new telemetry.

## Fixes

- Import decrypted RPCS3 saves directly from a folder, ZIP or save file. The importer now supports PS3 layout 38 alongside layout 36, and explains when an encrypted console save needs its matching protection file. [Issue #94](https://github.com/saulob/dragons-crown-pro-pc/issues/94)
- Show backups from every region, restore a save's own backups and preview cross-region imports. Imports and restores back up the destination before replacing it.
- Restore missing Appearance Editor controls and recover supported version 3 appearance stores. Preserve character ownership across consecutive Editor saves and supported backup restores.
- Correct Japanese party and cooking voice selection for **DCP-EBJ9GG**, a follow-up in the Voice Language area. [Issue #69](https://github.com/saulob/dragons-crown-pro-pc/issues/69)

## Validation

- 34 headless suites passed on Windows and 34 on Linux. All 742 Worker tests passed. Online HLE ran on Windows and compiled on Linux, where execution was limited by the installed Node version.
- The parity matrix passed **14,056 checks per platform**. Six original executables were inspected, and the remaining two builds passed the automated contract.

| Region | Supported builds |
| --- | --- |
| USA | CUSA10454 1.00, 1.01 |
| Japan | CUSA07001 1.00, 1.02, 1.03 |
| Asia / Hong Kong | CUSA10209 1.00, 1.02 |
| Europe | CUSA10487 1.03 |

- Persistent identity and combat checkpoint recovery were validated on Windows and Linux. The Windows x64 Release ZIP and Linux x86-64 Release AppImage passed package audits and checksum verification, with zero new warnings.
- The AppImage targets glibc 2.31 and its highest imported symbol version is `GLIBC_2.30`. FUSE, automatic extract-and-run and relaunch passed synthetic checks. The automated results do not establish gameplay coverage on every build or device.

## VirusTotal

The maintainer checked the four final files below before publication. The two executable hashes are for the files inside the final Windows ZIP.

VirusTotal is an additional verification signal and not an absolute guarantee of safety

| File | SHA-256 | VirusTotal |
| --- | --- | --- |
| `DragonsCrownProPC-v1.6.0-windows-x64.zip` | `c7d2da4c190ca8d3914e01a19e69b8ff0a177eb7b8ea46c134f0474a77a06fe2` | [VirusTotal](https://www.virustotal.com/gui/file/c7d2da4c190ca8d3914e01a19e69b8ff0a177eb7b8ea46c134f0474a77a06fe2?nocache=1) |
| `DragonsCrownProPC-v1.6.0-x86_64.AppImage` | `2522ffb8a3c5072263e5335c3fe7f4faa8829e9ff9a1e7ea90f2073bd9037346` | [VirusTotal](https://www.virustotal.com/gui/file/2522ffb8a3c5072263e5335c3fe7f4faa8829e9ff9a1e7ea90f2073bd9037346?nocache=1) |
| `dragons_crown_pro.exe` | `5384024e388d211f58a84d930978085a67d7e6bb68f68e40adfb7d5df3075990` | [VirusTotal](https://www.virustotal.com/gui/file/5384024e388d211f58a84d930978085a67d7e6bb68f68e40adfb7d5df3075990?nocache=1) |
| `trg-updater.exe` | `c3433ad82b1c71ac7db1cc9b830ae77a9cf884b5f577dc5382434c7aa4b2fa90` | [VirusTotal](https://www.virustotal.com/gui/file/c3433ad82b1c71ac7db1cc9b830ae77a9cf884b5f577dc5382434c7aa4b2fa90?nocache=1) |

## Known Limitations

- Guest combat totals may be incomplete after a host change mid-stage in parties of three or more. With an older host that sends no combat telemetry, guest results stay off the competitive Combat boards.
- Status-effect damage over time, hits on objects and damage dealt by AI allies are outside the combat totals. Native high-refresh Boss Battle wins can count, while their fight times remain outside the timed rankings until verified.
- If the game reports an ambiguous character identity, combat totals for that character are skipped. Legacy looks and overrides without a reliable owner stay stored, and the game uses the default appearance or stats until it can identify the character.
- Vulkan 1.1 and 1.2 were tested with the compatibility paths forced on a modern GPU. Results on older cards depend on their driver features. The Adreno flashing report and the Chimera Damage Multiplier report remain open. [Issue #84](https://github.com/saulob/dragons-crown-pro-pc/issues/84) · [Issue #97](https://github.com/saulob/dragons-crown-pro-pc/issues/97)

## Downloads

### Windows 10 / 11 x64

[Download the Windows ZIP](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.6.0/DragonsCrownProPC-v1.6.0-windows-x64.zip) · [Windows SHA-256 file](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.6.0/DragonsCrownProPC-v1.6.0-windows-x64.zip.sha256)

Extract the ZIP to a writable folder and run `dragons_crown_pro.exe`.

### Linux x86-64 / Steam Deck

[Download the Linux AppImage](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.6.0/DragonsCrownProPC-v1.6.0-x86_64.AppImage) · [AppImage SHA-256 file](https://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.6.0/DragonsCrownProPC-v1.6.0-x86_64.AppImage.sha256)

Make the AppImage executable and run it. For a first install, use the launcher's **Install game...** option with your own game package. The launcher updater preserves installed game files, saves, settings and logs. [Installation guide](https://github.com/saulob/dragons-crown-pro-pc/blob/v1.6.0/README.md#installing)

## SHA-256

| Package | SHA-256 |
| --- | --- |
| `DragonsCrownProPC-v1.6.0-windows-x64.zip` | `c7d2da4c190ca8d3914e01a19e69b8ff0a177eb7b8ea46c134f0474a77a06fe2` |
| `DragonsCrownProPC-v1.6.0-x86_64.AppImage` | `2522ffb8a3c5072263e5335c3fe7f4faa8829e9ff9a1e7ea90f2073bd9037346` |

The executable hashes are in the VirusTotal table. Both downloadable checksum files use `<sha256>  <file name>`.

## Thank you

Thanks to everyone who played, tested, opened Issues and sent Bug Reports or logs. Thanks to [@Rex12-dude](https://github.com/Rex12-dude) for reporting the RPCS3 import issue and [@ViZaJ](https://github.com/ViZaJ) for sharing a sample save. Thanks to [@Yagami-kun](https://github.com/Yagami-kun) for following up on voice behavior. The initial online integrity work is documented in [PR #96](https://github.com/saulob/dragons-crown-pro-pc/pull/96). [Issue #94](https://github.com/saulob/dragons-crown-pro-pc/issues/94) · [Issue #69](https://github.com/saulob/dragons-crown-pro-pc/issues/69)

## Full comparison

[View the complete v1.5.1 to v1.6.0 comparison](https://github.com/saulob/dragons-crown-pro-pc/compare/v1.5.1...v1.6.0)
