# Android storage

Status: **on-device installation implemented (AND-07), not built; untested on a device.** The desktop folder layout and
install pipeline are documented in [LAUNCHER.md](LAUNCHER.md) ("Folders and defaults", "Install") and
[BOOTSTRAP.md](BOOTSTRAP.md).

## Installing the game on the device (AND-07)

The Android package installs the game itself, with the desktop installer compiled into `libdcp_android.so`: no PC
preparation, Termux, Wine, root, network or remote service. The launcher offers:

| Action | Source | What happens |
|---|---|---|
| Import PKG | one `.pkg` document (`ACTION_OPEN_DOCUMENT`) | read through its descriptor, never copied |
| Import Game Folder | an extracted PS4 game folder (`ACTION_OPEN_DOCUMENT_TREE`) | copied into the app, installed, copy removed |
| Import Prepared Game (development) | a desktop installation's `game` folder, its `prepared` folder or one build's folder | as a game folder, with the desktop patches undone first |
| Installed Game Information | the app's game folder | installed builds, the active one's readiness, Android runtime status |
| Check Imported Game | the active build | the desktop readiness check plus the `boot.bin` header |
| Loader Check | the active build | the loader's steps up to the entry point; the game never runs |

The picker grants read access to the one chosen document or tree; the app requests no storage permission.

### Pipeline

Every action runs in the `:native` worker process (`NativeWorkerService`), so a fault cannot end the launcher:

1. **Reading game metadata.** A package is opened with `Package::OpenDescriptor` (`launcher/pkg_extract.cpp`): `fstat`
   must report a regular file (a provider that only streams the document is refused with "not a seekable file"), the
   descriptor is duplicated and read with `pread` at 64-bit offsets. `param.sfo` gives the title, title ID, content ID,
   `APP_VER`, `VERSION` and category, matched against `launcher/game_profile.cpp` with `CheckPackageIdentity`, as the
   desktop does. A folder is first listed through the document API (names checked, depth and entry count bounded).
2. **Validating source.** The package's file table is read (fake packages are decrypted with the public fake-package
   keys, as on the desktop); the data size plus a 256 MiB margin must be free in app storage before anything is
   written. A folder's size is checked the same way before it is copied.
3. **Extracting or importing files.** `InstallPackageDescriptor` / `InstallGame` (`launcher/game_install.cpp`) unpack
   or copy into a staging folder (`.install-temp`) beside the destination. A folder is copied into
   `files/install-source` in 1 MiB buffers and installed from there with hard links; the copy is removed afterwards.
   Packages are unpacked by a three-stage pipeline (see "Extraction performance" below); the progress text shows the
   smoothed speed and the time left.
4. **Preparing executable**, 5. **Generating runtime data**, 6. **Validating installation**: the desktop
   `BuildBootImage` and `CheckGameFiles` (executable fingerprint, boot image, language resources).
7. **Activating installation**: the desktop rename with `.install-backup`; an interrupted activation is finished or
   rolled back by the next install (`FinishInterruptedInstalls`).

A package whose build is already installed, prepared and valid completes at stage 2 without extracting: the panel shows
`Result: Already installed`, the game information is refreshed and a dialog offers **Reinstall** or **Keep the
installation**. Reinstall runs the full pipeline for the same package (`InstallRequest::reinstall`, the desktop
`InstallHooks::replace_active`): the new copy is extracted, prepared and validated in `.install-temp`, and only then
swapped in with the desktop `.install-backup` rename and rollback, so a failure or cancel leaves the current installation
untouched; nothing is deleted beforehand. Every result (installed, already installed, cancelled, failed) ends the busy
state, shows a result line and the elapsed time, and refreshes the installed-game information.

Updates are laid over the installed base exactly as on the desktop, and an update installed without its base is
refused with the desktop message. Packages the desktop refuses (encrypted retail packages, unsupported executables,
other titles) are refused with the same reason; a supported build that Android cannot run yet is installed and
reported as such ("Android runtime: ... not a runtime target on Android yet").

### Layout

`files/game/prepared/<build>` and `files/game/image/<build>`: the desktop `game\prepared` and `game\image` folders,
with the same build folder names, preparation marker and boot image. The loader check and the game check use the
desktop `ActiveBuildPaths` / `LastPreparedBuild`. Files from the earlier flat import layout (`files/game/image/boot.bin`)
are reported as such; import the game again.

### Cancel, failures and cleanup

- Cancel sets the installer's cancel flag (checked at every buffer) and the folder copy's; the installer removes its
  staging folders and leaves the previous installation as it was. If it has not stopped after 15 s, or on a second
  Cancel, the worker process is stopped; the next install finishes or removes the interrupted staging.
- A failure at any stage reports the reason and leaves the previous installation unchanged.
- Deletions are limited to the installer's own folders: `.install-temp` / `.install-backup` beside the builds (desktop
  rules) and the fixed `files/install-source` and earlier `files/game.importing` names, checked on canonical paths,
  never following symbolic links. The source document or folder is only read.
- Installs have no time limit; other operations keep their deadlines. One operation runs at a time; the worker refuses
  a second install, and the desktop install lock guards the game folder.

### Extraction performance

The first complete install on a physical device (Realme RMX3630, Android 14, the USA CUSA10454 1.00 package, 5 839 257 600
bytes, 5879 MiB unpacked in 9 files, ARMv8 AES, FEXCore 25/25) took 3365.1 s, of which extraction was 3320.6 s (98.7 %,
an average of 1.77 MiB/s). Metadata (0.7 s), source validation (3.6 s), executable verification (1.0 s), runtime
preparation (38.2 s), final validation (1.0 s) and activation were not the problem. The log showed minutes of no
progress that ended each time the screen was woken, at 29 to 30 degrees C, so the device was not throttling
thermally.

Causes found in the source and the log (not yet measured on the device after the changes below):

- **No optimization.** Gradle builds `libdcp_android.so` as Debug, and the compile commands of the installer sources
  carry `-g` and no `-O` (clang's default is `-O0`). The AES-XTS mask loops, the byte-wise XORs, the zlib wrapper and
  the SHA-256 code ran unoptimized. The whole APK is deliberately not switched to Release: only the installer closure
  (`android/native/CMakeLists.txt`, `installer_sources`) is compiled with `-O2` (`DCP_ANDROID_INSTALLER_OPT`, empty
  restores the build type's flags), keeping `-g` and the runtime, loader and Vulkan code as they were.
- **Background CPU restriction.** The `:native` process was only bound by the activity: with the screen off it was
  not a foreground process, and Android confined it to the background CPU group. While an install runs the service is
  now a foreground service of type `dataSync` (notification channel "Game installation", permissions
  `FOREGROUND_SERVICE`, `FOREGROUND_SERVICE_DATA_SYNC`, `POST_NOTIFICATIONS`), holds a partial wake lock (`WAKE_LOCK`,
  at most 6 hours, released when the install ends), the install thread runs at foreground priority and the launcher
  keeps the screen on. If the foreground start or the wake lock is refused it is logged and the install goes on. The
  notification permission is not requested: without it the foreground service still runs, only its notification is
  hidden.
- **The chunk path itself.** A 16 MiB chunk was read, XOR-masked in a byte loop, decrypted, masked again, zero-filled
  and inflated with `uncompress` (one zlib stream allocated per 64 KiB block), then written, strictly one stage after
  the other, with three 16 MiB buffers. AES ran one block at a time, a dependent chain that leaves the AES unit idle.

What changed (all byte-identical in output; keys, validation and crypto are unchanged):

- `launcher/pkg_xts.h`: AES-XTS in 64 KiB slices with word-wise masks (no mask array, no byte loops), so the data stays
  in cache between the mask passes and the AES call. It is built on `AesKey` ECB, so the CNG and OpenSSL backends keep
  working.
- `launcher/crypto_openssl.cpp` (OpenSSL `libcrypto`): ECB uses OpenSSL's ARMv8 Cryptography Extensions or AES-NI
  code, detected at run time, over each 64 KiB slice in one call.
- `launcher/pkg_extract.cpp`: chunks of 4 MiB (`kExtractChunkBytes`); one reused `z_stream` for every block; no zero
  fill of the output; `posix_fadvise(SEQUENTIAL)`; unbuffered file writes of whole chunks. Extraction is three stages in
  three threads (read, decrypt and inflate, write) with three slots in flight (about 24 MiB instead of 48 MiB). The
  writer is the calling thread, the only one that calls `progress` and the file callbacks, so cancellation and the
  JNI listener are unchanged; a failure or cancel aborts the queues and joins both threads before returning.
  `ExtractOptions::pipelined = false` runs the same stages in the calling thread.
- `android/native/jni_bridge.cpp`: progress reaches Java at most four times a second; the cancel flag is still checked
  on every chunk.
- `InstallProgress`: speed is an exponential average (20 s time constant, sampled once a second) and the time left is
  derived from it; both are shown only once a second of progress has been seen in the stage.

Metrics in the session log: the environment (crypto backend, three threads, chunk size, the installer's optimization
flag and whether the compiler was optimizing); one line per file of 1 MiB or more (bytes read and written, duration, MiB/s,
read, decrypt, inflate and write seconds with read and write call counts, stored and deflated block counts); an
aggregate line every 10 s (total, average and last-interval MiB/s and the stage times so far); an `extraction:` line in
the install report; and the existing total duration. Stage times are summed per thread, so with the pipeline running
they add up to more than the wall time: the largest of them is the bottleneck. Nothing is logged per sector or block.

The second device log after these changes showed none of them: the APK on the phone was the one built before them. The
native library had been rebuilt with `-O2`, but the Java sources failed to compile, Gradle produced no APK, and the
earlier APK was still in the output folder under the expected name. That log also showed where the stalls come from:
the launcher was paused with the screen off, the `:native` process dropped to "top sleeping" and, without a wake lock,
the device suspended; progress resumed only when the screen was woken (29 to 30 degrees C, no throttling). Before the
stall the unoptimized extraction ran at about 16 to 20 MiB/s. `tools/build-android.ps1` now embeds a build fingerprint
and refuses to leave an older APK behind (see [ANDROID_BUILD.md](ANDROID_BUILD.md)), and the log shows whether the
foreground service and the wake lock are active:

- `install environment:` names the build fingerprint, the crypto engine, install or reinstall, the pipeline (three
  threads, three 4 MiB buffers, 64 KiB XTS slices, one reused inflate stream), whether the extraction code was
  optimized and the heartbeat period.
- `install keep-awake:` reports the foreground service (type `dataSync`, notification shown or blocked) and the wake
  lock, or why either was refused; the release reports how long it was held.
- `install power:` every 10 s when something changes: screen on or off, the `:native` process importance (125 is a
  foreground service, 325 is "top sleeping"), wake lock held, thermal status, battery saver and device idle.
- `heartbeat:` every 10 s from its own thread, independent of the progress callbacks: the stage, the time since the
  last heartbeat (marked late when the process was frozen), the device sleep time in that interval (boot clock minus
  monotonic clock), process CPU, bytes written and MiB/s, what each extraction thread is doing and for how long
  (reading, decrypting, inflating, writing, waiting for data or for a free buffer), the queue depths and the CPU time
  of each thread. A stage stuck in one activity, a late heartbeat with device sleep, or wall time without CPU time
  identifies a blocked stage, a suspended device or slow I/O.

What can only be settled on the device: the FUSE read and write throughput of the document provider and of app storage,
the real effect of `-O2`, and whether the foreground service removes the stalls. The 10-minute target is a target, not
a measured result; the next device log's per-file, interval and heartbeat lines show which stage limits it.

### Logs

The numbered session log (`files/logs/dcp_android_NNN.log`) records the source type, the identified title, region and
version, each stage, progress every 10 %, the storage check, the OpenSSL version and the AES known-answer result, the
extraction metrics above, the files written, the executable fingerprint, the Android runtime status, the duration and the exact failure reason. Source
document names are not logged (the source is "selected package" or "selected folder"); no key is logged.

### Crypto

The Android package uses the Linux backend of `launcher/crypto.h`, `launcher/crypto_openssl.cpp`, over a static
OpenSSL `libcrypto` built by `tools/build-android.ps1` (see [ANDROID_BUILD.md](ANDROID_BUILD.md)); Windows keeps CNG
(`crypto_win.cpp`). It decrypts what the desktop backends decrypt (the public fake-package keys in
`launcher/pkg_keys.h`) and nothing else.

## Game Storage: choosing where the game is installed (2.1.0)

Status: **implemented, not built; untested on a device.** Behaviour on real SD cards, USB drives and file systems
depends on the device and has not been validated yet.

The game files (the prepared builds and their boot images, about the size of the game) can be installed on internal
storage, on a microSD card or on another removable volume the system offers to the app. Everything else stays on
internal storage: saves, `dcp.ini` and every other setting, Character Integrity, appearance and overrides, Combat
Statistics, trophies, leaderboards, friends and online identity, the GPU drivers and their history, shader and
translator caches, logs and diagnostics, and the records of installs and moves. Nothing of yours is written to the card.

**Where the files go.** Only the app's own folder on each volume is used (`getExternalFilesDirs`), so the app asks for
no storage permission, and the files are removed when the app is uninstalled. The primary shared storage is the same
partition as internal storage and is not offered as a second place. A volume is recognised by its file-system UUID,
never by its position in the list. On a card the game lives in `Android/data/<app>/files/game-<id>/`, which holds
`prepared/`, `image/` and an identity file; an installation made by 2.0.0 stays in `files/game/` and is used where it is.

**Installing.** After a PKG or game folder is chosen, the launcher reads its metadata (nothing is unpacked or copied
yet) and shows **Install Game**: the game, region, version and Title ID, a card for each location with its free and
total space, the space required, what remains afterwards, and a reminder that saves and settings stay on internal
storage. A location without enough room, read-only, or on FAT32 when a game file is 4 GB or larger, cannot be chosen
and says why. When internal storage is too small, the SD card is selected and the dialog says so. A PKG is never
copied; a game folder is copied onto the chosen volume, installed from there with hard links, and the copy removed.
Updates, reinstalls and other versions go to the location of the installed versions: all versions stay together.
An update whose base game is not installed is refused before anything is written. All staging uses the chosen volume;
installing on a card needs no free space on internal storage beyond the small records.

**When a new location becomes active.** Choosing a location writes nothing to the record of the active installation.
The new location is only the installation's target until the game is installed there and passes the readiness check;
only then is it recorded as active. A cancelled or failed install, the app being ended, or the card being removed before
that point leave the previous installation active and untouched; the empty target folder is removed, or, if its card is
absent, kept and listed until the card returns.

**Default Installation Location** (Play page, Game Storage section): Ask every time (default), Internal Storage, SD Card
or another listed volume. It only decides which card is selected first; every installation still asks, and changing it
never moves an installed game.

**Move Game Installation** moves every installed version to another volume without the original package. The copy goes
to a staging folder on the destination, each file is hashed (SHA-256) as it is read and again after it is written,
hard links are kept where the destination supports them, and the desktop readiness check runs on the copy. Only then is
the new location recorded; the old copy is removed afterwards. A cancel, an I/O error, a full or removed card before
that point removes the partial copy and leaves the game where it was; the error shown names the cause (full storage, a
file too large for the destination's file system, read-only or removed storage). The destination's identity is checked
again right before the new location is recorded, so a card swapped during the move is never recorded. If the old copy
cannot be removed (its card was removed), the new location is used and the old copy is removed at a later start.

**Interruptions.** A move is recorded in internal storage at each step. When the launcher opens after the app was ended
mid-move, an unfinished copy is removed, a verified copy is checked again and activated, and an activated move finishes
its cleanup. An install that was ended after its files were complete is activated; otherwise it is rolled back. Nothing
is deleted on a volume that is absent or whose identity is not proven, and nothing is removed or activated while an
installer is writing to the old copy; the step waits. A folder's name is never enough to remove it: a game folder needs
the identity file of that installation on that volume, and a move's copy folder needs the move's record or the identity
file written into it.

**Card removed.** The launcher keeps working: the Play page shows **Game storage unavailable** with **Retry** and
**Change Location**, and Play and installs are disabled. The game is not treated as uninstalled and nothing is installed
on internal storage by itself. The same card returning restores Play; a different card, even with the same folder
name, is not trusted. **Change Location** explains that the files on the missing card cannot be transferred and offers
**Install Again...**: the game is installed from its package or folder, and the location is chosen and confirmed in
Install Game before anything is written. The installation on the missing card stays active until the new one is
complete; it is then listed as an **Old game copy** and is never deleted by itself. When the card returns, the Game
Storage section offers **Remove...** with a confirmation, and only a folder whose identity file matches is removed. A
card removed while the game runs stops the game; saves are on internal storage and stay available with or without it.

**File systems.** FAT32 cards cannot hold files of 4 GB or more; exFAT, ext4 and f2fs can. Where hard links are not
supported (FAT32, exFAT), a folder install and an update need more room, and the space shown includes it.

**Recovery tools.** Import PKG, Import Game Folder and Import Prepared Game in the recovery tools install to the active
location. A folder is copied onto that location's volume (`install-source-tools/`), installed from there with hard
links and the copy removed, so a card install needs no room on internal storage. While the active location's storage
is absent they refuse and write nothing; installing elsewhere is done from the launcher (Change Location).

**Permissions.** Game Storage uses only the app's own folders and the system pickers. It does not depend on All files
access (`MANAGE_EXTERNAL_STORAGE`, still declared in the manifest by an earlier feature) and works the same when that
access is not granted.

Records, all in `files/game/` on internal storage: `game-storage.ini` (the active location),
`game-storage-default.ini` (the default), `game-storage-install.ini` (an install's target until it is activated),
`game-storage-move.ini` (a move in progress) and `game-storage-retired.ini` (old copies left on absent storage). Logs name volumes as
`<internal-storage>` or `<sd-card abcd...>`, never by path or full UUID.

## Implemented in phase 02 (superseded by AND-07)

- **Logs**: `files/logs/dcp_android_NNN.log` (the newest ten are kept), mirrored to logcat with tag `DCP`; stdout and
  stderr of native code (FEXCore included) are captured into it; fatal signals are appended before the previous handler
  runs. "Export diagnostic log" writes the session and the current log to a document the user chooses
  (`ACTION_CREATE_DOCUMENT`).
- **Boot interface** (`dcp_game_boot` in `android/native/game_boot.c`): loads the installed build's `boot.bin`, mounts
  read-only `prepared/<build>` as `/app0` and writable `<game_dir>/user` for saves/trophies, binds HLE imports via
  FEXCore veneers, executes linked module initializers and the real entry point, and reports milestones, missing
  imports or guest faults cleanly.

Still proposed: saves and settings below.

## Requirements

- No root, no system modification, no broad storage permission.
- The player supplies their own game package; the app never downloads game data.
- Install, update, version switching and rollback behave as on the desktop: a failed install leaves the previous one
  intact.
- Saves, settings and character data keep their desktop formats, so they can move between PC and Android.

## Folder mapping

The desktop resolves four folders next to the executable (`launcher/paths.cpp`). On Android the same four roles map to
app-specific storage, which needs no permission:

| Role | Desktop (packaged) | Android |
|---|---|---|
| Prepared game (`/app0`) | `game\prepared\<build>` | `<app files>/game/prepared/<build>` |
| Boot image | `game\image\<build>` | `<app files>/game/image/<build>` |
| User data, `dcp.ini`, saves | `user` | `<app files>/user` |
| Logs | `logs` | `<app files>/logs`, mirrored to logcat |
| Translator code cache | (none) | `<app cache or files>/fex-cache/<build>` |

`<app files>` is either internal app storage (`Context.getFilesDir()`) or app-specific external storage
(`Context.getExternalFilesDir()`). Internal storage is private and usually on the fastest partition; app-specific
external storage is easier to reach over USB on some devices. Both are removed when the app is uninstalled unless the
user chooses to keep app data (`android:hasFragileUserData`). User data stays on internal storage; the game files may be
on another volume (see "Game Storage" above).

Build names, folder names inside each root, and every file format stay as on the desktop.

## Importing the package

Implemented in AND-07; see "Installing the game on the device" above. PS4 save backups and PS3 save imports through
the same picker remain proposed.

Space: the PKG stays where the user keeps it; only the prepared game is written to app storage. A folder is copied into
the app first, so its size must be free once (its files are then hard-linked, not copied again).

## Hard links and layered updates

`TransferFile` in `launcher/game_install.cpp` first tries `create_hard_link` and falls back to copying on POSIX. The
JP and HK updates are layered over a hard-linked copy of version 1.00. Whether SELinux allows hard links between files
of the same app in app storage is not confirmed on the device (E); the folder import relies on it to avoid a second
copy. If it does not, the fallback keeps installs correct but doubles
the space used by layered builds; the launcher reports the space needed before starting.

## Saves and settings

- Campaign saves stay in `user/savedata/` in the same format; character appearance (`user/character_appearance.dat`),
  overrides (`user/character_overrides.dat`), `dcp.ini` and the other user files are unchanged.
- **Moving saves between PC and Android**: an export that writes the user folder (or the saves only) to a location the
  user picks, and an import that reads one back, both through the document picker. The existing save backup and
  restore logic (backup before every write, verification) is reused.
- **Settings**: `dcp.ini` is shared in format; Android-only keys are added
  under their own names (the touch controller settings and the driver choice are separate files in app storage), and desktop builds keep ignoring keys they do not own, as they do today. Settings that do not
  apply on Android (window modes, OpenGL and Direct3D 11, the desktop updater) are reported as not available.
- Existing save-integrity rules, including the character integrity checks for online play, are unchanged.
- **Interrupted saves** (Android): save files are written in place exactly as on the desktop (truncation, offsets,
  several descriptors and closing behave the same). Before the first change to each file while a save is mounted for
  writing, the file is copied to `<dir>.sce_sys/.dcp-journal` (or recorded as new), and the journal is deleted when the
  game unmounts the save. A worker stopped or killed mid-save leaves the journal behind, and the next mount of that save
  puts the previous files back before the game reads them. The journal's index is removed first when committing, and
  only after every save file still open is synced, so a finished save is never rolled back. The launcher puts back a
  stopped save the same way before it reads saves (not while the game runs). Desktop builds do not journal.
- **Stopping the game on Android**: Exit Game and leaving the game screen first wait, for at most five seconds, for a
  save the game is writing to finish; the wait runs off the UI thread. A save in progress is logged
  (`game boot: stop waits for the save in progress`). The game still saves only at its own save points (the Inn
  character select, stage results): progress after the last save point is lost when the game stops, as on a PS4.

## Logs and reports

- Each game run writes its own numbered log to `<app files>/logs` and mirrors it to logcat with a fixed tag; the
  launcher closes it with the run's outcome from the system's exit record ([ANDROID_TESTING.md](ANDROID_TESTING.md),
  "Diagnostic log and export").
- The in-app bug report sends the same data as on the desktop ([ONLINE.md](ONLINE.md), "Bug reports"), with the
  platform reported as `Android`.
- The desktop crash dump (a Windows minidump) has no Android equivalent an app can produce; Android writes its own
  tombstones, which an app reads only through its own exit records, and often not at all. The runtime's own fault report (guest registers from the translator, module
  and call site) is written to the log instead (see [ANDROID_ARM64.md](ANDROID_ARM64.md), "Signals and faults").

## What is not used

- `MANAGE_EXTERNAL_STORAGE`: restricted on Google Play and unnecessary with the document picker. uncharted-android
  uses it; this design does not.
- `requestLegacyExternalStorage`: only meaningful when targeting API 29 or lower.
- Executing files from storage: Android 10 and later forbid it for apps targeting API 29 or higher. All program code
  ships inside the APK. The translator's code cache is generated data in app storage; uncharted-android validates each
  cache file (a trailer tied to the image and build, an `fsync` before the rename, a crash guard that drops a cache
  implicated in a crash) before mapping it. Whether a cache file may be mapped executable under the device's SELinux
  policy, or must be copied into anonymous executable memory, is checked in phase 04.
