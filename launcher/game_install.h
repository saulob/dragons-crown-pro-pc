// Installs the game from the player's own fake PKG (or an already extracted game folder): checks it, unpacks or lays
// it out in staging folders next to the prepared game, builds the boot image, checks the result and only then swaps it
// in. Settings, saves, logs and the shader cache live elsewhere and are never touched.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "game_files.h"
#include "pkg_extract.h"

namespace dcp {

// How an installed build's folder was created.
enum class InstallProvenance {
    kNone,
    kBasePackage,       // installed from a base package (or extracted base game folder)
    kUpdateLayers,      // installed from an update package laid over the base game
    kCompletePackage,   // installed from a complete package (base + update together)
};

enum class InstallStatus {
    kInstalled,
    kActivated,
    kCancelled,
    kNotPackage,
    kUnsupportedPackage,
    kNotGameFolder,
    kWrongGame,
    kWrongVersion,
    kIncomplete,
    kReadFailed,
    kOverlapping,
    kForeignFolder,
    kNoSpace,
    kWriteFailed,
    kPrepareFailed,
    kUpdateNeedsBase,
    kUpToDate,
    kUnsupportedBuild,
    kOlderUpdate,
    kAlreadyContainsUpdate,
    kCompletePackageNeedsReplace,
    kExpectedUpdatePackage,
    kExpectedBasePackage,
    kUpdateForOtherTitle,
    kBusy,
};

// What the player asked to install. An update and a base package are refused for each other's action.
enum class PackageKind { kAny, kBase, kUpdate };

struct InstallResult {
    InstallStatus status = InstallStatus::kInstalled;
    std::string detail; // for the log, not the UI
    std::vector<std::string> diagnostics; // kUnsupportedBuild: the block for the log
    std::vector<std::string> site_report; // a build whose sites are only searched for: the block for the log
    std::vector<std::string> language_report; // an installed update: its base's, its own and the finished language slots
    uint64_t bytes = 0;
    size_t files = 0, linked = 0;
    const GameBuild* build = nullptr; // the build that was installed
    const GameBuild* recognized = nullptr; // kUnsupportedBuild: the build param.sfo identifies, whose executable differs
    std::string eboot_sha256;
    std::string eboot_canonical_sha256;
    ExecutableMatchKind executable_match = ExecutableMatchKind::kNone;
    ExecutableFormat executable_format = ExecutableFormat::kUnknown;
    std::string installed_label; // kOlderUpdate: the newer installed build
    std::string contained_version; // kAlreadyContainsUpdate: the version the installed complete package already is
    std::string update_title_id; // kUpdateForOtherTitle: the title ID of the update being installed
    std::string installed_title_id; // kUpdateForOtherTitle: the title ID of the installed game
    bool complete_package = false;         // the package is one of the build's complete packages
    bool installed_complete_package = false; // the build's own folder holds a complete package (reused or in the way)
    bool dlc_bundle = false;               // kUnsupportedDlc: a catalog bundle, refused because the game never uses it
    bool ok() const {
        return status == InstallStatus::kInstalled || status == InstallStatus::kActivated || status == InstallStatus::kUpToDate;
    }
};

struct InstallHooks {
    std::function<void(const char* phase)> phase;
    // Returns false to cancel. Cancelling is possible until the new files are activated.
    std::function<bool(uint64_t done, uint64_t total)> progress;
    // The file being unpacked or copied (its path inside the game), when set.
    std::function<void(const std::string& path)> file;
    // Timing callbacks and the pipeline switch of the package extraction.
    ExtractOptions extract;
    bool replace_active = false; // install the package even when its build is the active, ready one
    // Install update only, confirmed by the player: lay the update over the base in place of a complete package that
    // occupies the update's folder.
    bool replace_complete_package = false;
    PackageKind expected = PackageKind::kAny;
};

// The build is the one the source identifies as; it is installed into BuildPaths(roots, build). An update is laid over the
// installed base build of its title (kUpdateNeedsBase when that is not installed). Install update (expected kUpdate)
// refuses, before anything is written, an update of another title than the active build's (kUpdateForOtherTitle), one
// older than the active update of its title (kOlderUpdate) and one an active complete package already contains
// (kAlreadyContainsUpdate); the active update itself is up to date, never re-applied. A ready complete package in the
// update's folder that is not active is activated as it is (kActivated, installed_complete_package); one that is not
// ready is refused (kCompletePackageNeedsReplace). With replace_complete_package either is replaced by the update laid
// over the base. On any failure or cancellation that build's current installation is left as it was. The source is a
// .pkg file or a game folder.
InstallResult InstallGame(const std::filesystem::path& source, const GameRoots& roots, const InstallHooks& hooks = {},
                          std::span<const GameBuild> builds = SupportedBuilds());
InstallResult InstallFromPackage(const std::filesystem::path& package, const GameRoots& roots,
                                 const InstallHooks& hooks = {}, std::span<const GameBuild> builds = SupportedBuilds());
InstallResult InstallFromFolder(const std::filesystem::path& source, const GameRoots& roots,
                                const InstallHooks& hooks = {}, std::span<const GameBuild> builds = SupportedBuilds());
#ifndef _WIN32
// InstallGame for a package that is only reachable through an open descriptor (an Android document): read with pread,
// never reopened by path. `name` stands for the source in messages and the preparation marker.
InstallResult InstallPackageDescriptor(int fd, const std::string& name, const GameRoots& roots,
                                       const InstallHooks& hooks = {},
                                       std::span<const GameBuild> builds = SupportedBuilds());
#endif

// Puts a prepared tree's patched archives back to the originals their .undo records hold, as an update install does
// with the base it is laid over, so a copy of another installation's prepared folder installs as the original game.
InstallResult RestorePatchedArchives(const std::filesystem::path& app0);

// Lays an unpacked update over an installed base game in `staged_app0`, which must not exist yet. The base game is not
// changed: its files are linked, and the update's files replace the links. An update archive that lacks some of the
// base archive's entries is composed instead: the base's with the update's entries laid over it, or, for a build that
// keeps the base's languages, with only the update's entries outside the language slots.
InstallResult StageUpdate(const std::filesystem::path& base_app0, const std::filesystem::path& update_dir,
                          const std::filesystem::path& staged_app0, const GameBuild* build = nullptr);

struct InstallMessage {
    std::string title;
    std::string text;
};
InstallMessage DescribeInstall(InstallStatus status);

struct InstalledBuild {
    const GameBuild* build = nullptr;
    InstallProvenance provenance = InstallProvenance::kNone;
    bool active = false;
    bool has_image = false; // the boot image exists; the full readiness check runs when it is activated
};

// The builds with a complete preparation in their own folder, in table order. Only small files are read.
std::vector<InstalledBuild> InstalledBuilds(const GameRoots& roots, std::span<const GameBuild> builds = SupportedBuilds());

// Makes an installed build the active one without copying anything: kActivated, kUpToDate when it already is, or a
// failure (the active build unchanged) when its files do not pass the readiness check.
InstallResult ActivateInstalledBuild(const GameRoots& roots, const GameBuild& build,
                                     std::span<const GameBuild> builds = SupportedBuilds());

// The updates installed for a title.
struct InstalledUpdate {
    const GameBuild* build = nullptr;
    InstallProvenance provenance = InstallProvenance::kNone;
};
std::vector<InstalledUpdate> InstalledUpdatesOf(const GameRoots& roots, std::string_view title_id,
                                                std::span<const GameBuild> builds = SupportedBuilds());

struct RemoveAllResult {
    size_t removed = 0;
    size_t failed = 0;
    std::string detail;         // for the log, not the UI
    bool base_selected = false; // the title's base build is the active build afterwards
    bool base_missing = false;  // nothing was removed: the title's base is not ready to return to
    bool ok() const { return failed == 0 && !base_missing; }
};

enum class RemoveStatus { kRemoved, kNotUpdate, kNotInstalled, kForeignFolder, kInUse, kHasDependentUpdates };

struct RemoveResult {
    RemoveStatus status = RemoveStatus::kRemoved;
    std::string detail;
    bool ok() const { return status == RemoveStatus::kRemoved; }
};

struct RemoveBuildResult {
    RemoveStatus status = RemoveStatus::kRemoved;
    std::string detail;
    const GameBuild* fallback_build = nullptr; // new active build when the active version was removed, or nullptr
    bool was_active = false;
    bool ok() const { return status == RemoveStatus::kRemoved; }
};

// verify_files false only reads the small marker and metadata files, for a preview; removal always verifies.
const GameBuild* SelectFallbackBuild(const GameRoots& roots, const GameBuild& removed,
                                     std::span<const GameBuild> builds = SupportedBuilds(), bool verify_files = true);

// Removes one installed build's verified managed folders. Refuses removing a base while a dependent update of the same
// title is installed. When removing the active build, activates a validated fallback (same-region base first, then
// same-region ready build, then first ready build in table order) or leaves none active.
RemoveBuildResult RemoveInstalledBuild(const GameRoots& roots, const GameBuild& build,
                                       std::span<const GameBuild> builds = SupportedBuilds());

// Removes every installed update of one title, never the base, a complete package or another title, then makes the
// title's prepared base the active build. Nothing is removed unless that base passes the readiness check. A failure on
// one update does not stop the others.
RemoveAllResult RemoveInstalledUpdatesOf(const GameRoots& roots, std::string_view title_id,
                                         std::span<const GameBuild> builds = SupportedBuilds());

// Deletes what an interrupted removal left aside. True when nothing is left.
bool FinishInterruptedRemovals(const GameRoots& roots, std::span<const GameBuild> builds = SupportedBuilds());

// Puts back what an installation stopped during its swap left: the previous installation when the new one was not
// fully in place, else the new one, and clears staging leftovers. True when nothing is left.
bool FinishInterruptedInstalls(const GameRoots& roots, std::span<const GameBuild> builds = SupportedBuilds());

// True when the package was chosen in the wrong action: an update in Install game, or a base in Install update.
bool RefusedPackageKind(InstallStatus status);

} // namespace dcp
