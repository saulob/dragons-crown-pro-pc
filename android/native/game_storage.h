// Game Storage on Android: where the large, reinstallable game files (prepared/, image/, install staging) live, kept
// apart from the app's private data (files/game/user, settings, caches, logs), which always stays on internal storage.
// One record in internal storage names the active location; an identity marker on an external root ties it to that
// record, so another card or a half-copied folder is never taken for the installation. Plain C++, so desktop tests
// build it.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "game_files.h"

namespace dcp::android::storage {

namespace fs = std::filesystem;

inline constexpr char kInternalId[] = "internal";
inline constexpr char kAskEveryTime[] = "ask";
inline constexpr char kRecordFile[] = "game-storage.ini";
inline constexpr char kDefaultFile[] = "game-storage-default.ini";
inline constexpr char kMoveJournal[] = "game-storage-move.ini";
inline constexpr char kInstallTargetFile[] = "game-storage-install.ini";
inline constexpr char kRetiredFile[] = "game-storage-retired.ini";
inline constexpr char kMarkerFile[] = ".dcp-game-storage";
inline constexpr char kRootPrefix[] = "game-";
inline constexpr char kStagingPrefix[] = ".dcp-move-";
inline constexpr char kSourceCopy[] = "install-source";
// FAT32 cannot hold a file of 4 GiB or more.
inline constexpr uint64_t kFat32MaxFile = (4ull << 30) - 1;

enum class VolumeKind { kInternal, kSdCard, kUsb, kOther };

// A place the app may keep game files: internal storage or the app-specific folder of a mounted external volume, as
// LauncherActivity lists them (StorageVolumes.java).
struct Volume {
    std::string id;     // kInternalId, or the volume's UUID in lower case
    VolumeKind kind = VolumeKind::kInternal;
    std::string label;  // the system's description, for display
    fs::path app_dir;   // getFilesDir() or this volume's getExternalFilesDirs() entry
    uint64_t total = 0, free = 0;
    bool removable = false;
    bool writable = true;
};

// "volume\t<id>\t<kind>\t<removable>\t<writable>\t<total>\t<free>\t<path>\t<label>" lines; malformed lines are skipped.
std::vector<Volume> ParseVolumes(std::string_view text);
const char* KindKey(VolumeKind kind);
const Volume* FindVolume(const std::vector<Volume>& volumes, std::string_view id);
// "Internal Storage", "SD Card", "USB Storage" or the system's label.
std::string VolumeName(const Volume& volume);
std::string VolumeName(VolumeKind kind, const std::string& label);
// "<internal-storage>", "<sd-card>", ... for logs: no path, label or full UUID.
std::string LogName(VolumeKind kind, std::string_view id);

struct Record {
    std::string volume = kInternalId;
    VolumeKind kind = VolumeKind::kInternal;
    std::string label;
    fs::path root;          // the game storage root: game_dir itself on internal storage
    std::string storage_id; // 32 hex digits; empty on internal storage
    bool internal() const { return volume == kInternalId; }
};

std::string NewStorageId();
bool ValidStorageId(std::string_view id);
std::string FormatRecord(const Record& record);
std::optional<Record> ParseRecord(std::string_view text);
// Reads <game_dir>/game-storage.ini. `present` is false when there is no record at all.
std::optional<Record> ReadRecord(const fs::path& game_dir, bool* present = nullptr);
// Written through a synced temporary file and a rename, so a reader sees the old record or the new one.
bool WriteRecord(const fs::path& game_dir, const Record& record, std::string& error);
// The root an external location uses on a volume.
fs::path ExternalRoot(const fs::path& app_dir, std::string_view storage_id);

enum class State {
    kAvailable,
    kMissing,  // the volume holding the installation is not mounted or its folder is gone
    kMismatch, // a volume answers at that place, but its folder is not this installation
    kInvalid,  // the record cannot be read or names an unsafe place
};
const char* StateName(State state);

struct Location {
    State state = State::kAvailable;
    Record record;
    std::string reason; // for the log
    bool legacy = false; // no record yet: the 2.0.0 layout in game_dir
    bool available() const { return state == State::kAvailable; }
};

// Where the installation is. With `volumes` (the launcher's listing) the record's volume must be among them and its
// current folder is used; without (the game and worker processes) the recorded root and its marker decide.
Location Resolve(const fs::path& game_dir, const std::vector<Volume>* volumes = nullptr);
GameRoots RootsFor(const Location& location);

struct Recovery {
    bool journal = false;   // a transaction was found
    bool pending = false;   // it is still waiting for a volume
    std::string text;       // what was done, for the log
};

// Registers an installation without a record (2.0.0) as internal storage; nothing is moved. Idempotent.
bool EnsureRecord(const fs::path& game_dir, std::string& error);
// --- Install target ---------------------------------------------------------------------------------------------------
// A new installation goes to a target that only becomes the active location once it is installed and validated: a
// cancelled or failed install, a killed process or a removed card leave the record, and the installation it names, as
// they were.

struct InstallTarget {
    Location location;    // where the installer writes
    bool pending = false; // a new location, committed by CommitInstall; false installs into the active location
};
// Refused while installed builds exist at an available location on another volume (Move Game Installation keeps them
// together) and while a move is unfinished. An external target gets its own game-<id> folder and marker.
std::optional<InstallTarget> BeginInstall(const fs::path& game_dir, const std::vector<Volume>& volumes,
                                          const Volume& volume, std::string& error,
                                          std::span<const GameBuild> builds = SupportedBuilds());
bool InstallPending(const fs::path& game_dir);
// Makes the target the active location when a build there passes the readiness check. The previous location is kept
// as a retired copy when it is unavailable or still holds files; an empty managed folder is removed.
bool CommitInstall(const fs::path& game_dir, const std::vector<Volume>& volumes, std::string& error,
                   std::span<const GameBuild> builds = SupportedBuilds());
// After a cancelled or failed install: the target folder goes when it holds no build and its marker matches; one that
// cannot be checked (its storage is absent) or still holds a build is kept as a retired copy. Never touches the record.
void AbortInstall(const fs::path& game_dir, const std::vector<Volume>& volumes,
                  const std::function<void(const std::string&)>& log = {},
                  std::span<const GameBuild> builds = SupportedBuilds());
// An install interrupted by a killed process: committed when the target holds a valid build, else aborted; waits while
// the target's storage is absent.
Recovery RecoverInstall(const fs::path& game_dir, const std::vector<Volume>& volumes,
                        const std::function<void(const std::string&)>& log = {},
                        std::span<const GameBuild> builds = SupportedBuilds());

// --- Retired copies ---------------------------------------------------------------------------------------------------
// An earlier installation left on storage that was absent when the game was installed elsewhere. It is never deleted
// without the player's confirmation and a marker check.

struct RetiredCopy {
    Record record;
    fs::path root;        // its folder on the volume's current path
    bool present = false; // the volume is mounted and the folder carries the matching marker
};
std::vector<Record> ReadRetired(const fs::path& game_dir);
bool AddRetired(const fs::path& game_dir, const Record& record, std::string& error);
// The listed copies, without ones whose volume is mounted but whose folder is gone or not ours; `prune` also drops those
// from the stored list (the launcher's storage job only, so two threads never write it).
std::vector<RetiredCopy> RetiredCopies(const fs::path& game_dir, const std::vector<Volume>& volumes, bool prune = true);
bool RemoveRetired(const fs::path& game_dir, const std::vector<Volume>& volumes, std::string_view storage_id,
                   std::string& error);

// The preference for new installations: kAskEveryTime or a volume id. Kept apart from the record.
std::string ReadDefault(const fs::path& game_dir);
bool WriteDefault(const fs::path& game_dir, std::string_view value, std::string& error);

enum class FileSystem { kUnknown, kFat, kUnlimited };
// statfs, then /proc/self/mounts for a volume the system serves through FUSE.
FileSystem FileSystemOf(const fs::path& dir, std::string_view volume_id);
FileSystem FileSystemFromMounts(std::string_view mounts, std::string_view volume_id);
// A one-byte probe file and a link to it in `dir`, both removed. Nothing large is written.
bool ProbeHardLinks(const fs::path& dir);

enum class SourceKind { kPackage, kFolder, kUpdate };

struct SpaceNeed {
    uint64_t payload = 0;      // bytes the source unpacks to
    uint64_t largest_file = 0; // its largest file
    uint64_t base_bytes = 0;   // an update's base build, copied when it cannot be linked
    SourceKind kind = SourceKind::kPackage;
};

struct Destination {
    const Volume* volume = nullptr;
    uint64_t required = 0;  // the peak space the install takes on this volume
    uint64_t remaining = 0; // free space left afterwards, 0 when it does not fit
    uint64_t missing = 0;   // more space needed, 0 when it fits
    bool links = false;
    bool file_too_large = false;
    bool usable() const { return volume && missing == 0 && !file_too_large && volume->writable; }
};
inline constexpr uint64_t kInstallMargin = 256ull << 20;
// The peak: the unpacked data, a folder's copy unless it can be linked, an update's base copy unless it can be linked,
// and the installer's margin.
uint64_t RequiredBytes(const SpaceNeed& need, bool links);
Destination PlanDestination(const Volume& volume, const SpaceNeed& need, bool links, FileSystem fs_kind);
// The volume selected first: the default when it is usable, else internal storage when it fits, else the first that
// fits. `reason` explains a choice that is not the default.
size_t InitialChoice(const std::vector<Destination>& destinations, std::string_view preference, std::string& reason);

struct InstallSize {
    uint64_t bytes = 0;  // every file counted once per name
    uint64_t unique = 0; // hard-linked files counted once
    uint64_t largest = 0;
    size_t files = 0;
    bool ok = true;
};
InstallSize MeasureInstallation(const fs::path& root);

// --- Move Game Installation ------------------------------------------------------------------------------------------

enum class MoveStage { kPreparing = 1, kCopying, kVerifying, kActivating, kCleaning };
const char* MoveStageName(MoveStage stage);

enum class MoveStatus { kMoved, kCleanupPending, kCancelled, kNoSpace, kFileTooLarge, kStorageUnavailable, kBusy, kFailed };

struct MoveResult {
    MoveStatus status = MoveStatus::kFailed;
    std::string detail;
    uint64_t bytes = 0;
    bool ok() const { return status == MoveStatus::kMoved || status == MoveStatus::kCleanupPending; }
};

// Test seam: called before each named step ("journal copying", "copy <file>", "verify", "rename", "record",
// "journal activated", "cleanup"). kFail makes the step fail; kCrash stops at once as a killed process would; the
// errno kinds make the step's next write (kSyncFailed: its next sync) fail with that error through the real error path.
enum class Fault { kNone, kFail, kCrash, kNoSpace, kFileTooLarge, kIoError, kReadOnly, kSyncFailed };
using FaultHook = std::function<Fault(std::string_view step)>;

struct MoveObserver {
    std::function<bool(MoveStage stage, uint64_t done, uint64_t total)> progress; // false cancels
    std::function<void(const std::string& line)> log;
    FaultHook fault;
};

// Copies the whole installation to `to`, verifies every byte against the source's SHA-256, activates it and only then
// removes the old copy. The old installation stays valid until the record names the new one.
MoveResult MoveInstallation(const fs::path& game_dir, const std::vector<Volume>& volumes, const Volume& to,
                            const MoveObserver& observer, std::span<const GameBuild> builds = SupportedBuilds());

// Finishes or rolls back an interrupted move. Never deletes on a volume that is absent or whose identity is unproven.
Recovery RecoverMove(const fs::path& game_dir, const std::vector<Volume>& volumes,
                     const std::function<void(const std::string&)>& log = {},
                     std::span<const GameBuild> builds = SupportedBuilds());
bool MovePending(const fs::path& game_dir);

// As the launcher opens: an interrupted move or install is finished or rolled back, a 2.0.0 installation is registered,
// a volume found at a new place is recorded, and copies an interrupted operation left behind are removed.
Location Refresh(const fs::path& game_dir, const std::vector<Volume>& volumes,
                 const std::function<void(const std::string&)>& log = {},
                 std::span<const GameBuild> builds = SupportedBuilds());

// The status an I/O error stands for: a full storage, a file too large for its file system, storage gone or read-only.
MoveStatus StatusOfError(std::error_code error, const fs::path& home);

// Removes `child` only when it lies directly in `parent`, is named `name_prefix...` and is no link. Never follows links.
bool RemoveManagedChild(const fs::path& parent, const fs::path& child, std::string_view name_prefix, std::string& error);

} // namespace dcp::android::storage
