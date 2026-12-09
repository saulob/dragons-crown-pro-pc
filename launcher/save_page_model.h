// What the Save page shows and does, as plain data and functions: the saves, their overview and DATA slots, the backups,
// and the backup, export, import and restore operations. No window needed.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "save_backup.h"
#include "save_data.h"
#include "save_discovery.h"
#include "save_import.h"

namespace dcp {

// The save chosen on the Save page, shared with the Editor. `generation` changes whenever the Save page replaced a save,
// so a page holding a copy of it reloads before it can write.
struct SaveSelection {
    std::filesystem::path save0;
    uint64_t generation = 0;
};

// Saves a stopped game left mid-save (Android's save journal, src/save_journal.h) are put back as they were before that
// save, as the game's next mount would, so the launcher never reads, backs up or replaces a half-written save and a later
// replacement is not undone by that mount. `game_running` is asked only when one is found: a running game owns them. The
// number of saves put back.
int RecoverStoppedSaves(const std::filesystem::path& user_dir, const std::function<bool()>& game_running);

// Every save of a Pro title id, as DiscoverSaves finds them.
std::vector<DiscoveredSave> DiscoverProSaves(const std::filesystem::path& user_dir, std::string_view active_title_id);

// "CUSA10454 / SAVEDATA00 (USA)".
std::string SaveIdentity(const DiscoveredSave& save);

enum class SaveFileStatus { kValid, kUnreadable, kWrongSize, kNotDragonsCrown, kBadCrc };
SaveFileStatus ClassifySave(const SaveModel& model);
const char* SaveStatusText(SaveFileStatus status); // English; drawn through Tr
const char* CrcStatusText(SaveFileStatus status);
// Under the Character Integrity rows (character_integrity.h). English; drawn through Tr.
inline constexpr char kIntegrityHelp[] =
    "Leaderboard eligibility is tracked per character. Gold Held has its own eligibility.";

struct SaveOverview {
    std::string platform;
    std::string region;
    std::string title_id;
    std::string save_name;
    SaveFileStatus status = SaveFileStatus::kUnreadable;
    std::string modified;
    std::string size;
    int populated_slots = 0;
    int characters = 0;
    bool current = false; // the installed game's title id
};
SaveOverview DescribeOverview(const DiscoveredSave& save);

struct SlotCharacter {
    std::string name;
    CharacterClass klass = CharacterClass::kFighter;
    int level = 1;
};
struct SlotOverview {
    std::string name;
    uint32_t gold = 0;
    std::vector<SlotCharacter> characters;
    bool empty() const { return characters.empty(); }
};
// The three DATA slots of a valid save; nothing for an invalid one.
std::vector<SlotOverview> DescribeSlots(const SaveModel& model);

// "20261122-101010-123" -> "2026-11-22 10:10:10"; anything else is shown as stored.
std::string BackupTimeText(std::string_view timestamp);
// The region of a Pro title id ("USA", "Japan", "Asia/Hong Kong", "Europe"), or "" when it is unknown.
std::string BackupRegion(const BackupInfo& backup);
struct BackupRow {
    BackupInfo info;
    std::string when;   // the backup time, else the file's modification time; "(2)", "(3)"... when repeated
    std::string size;
    std::string region; // "" when unknown
    bool of_save = false; // its valid .meta names the selected save: Restore; any other backup is imported
};
// The backups of one save (same title id and savedata folder, from a valid .meta), in the order given. Rows with the
// same time read "(2)", "(3)"... so each row has a name of its own.
std::vector<BackupRow> BackupsOfSave(std::span<const BackupInfo> backups, const DiscoveredSave& save);

// The Backups list filter. Every backup stays on disk whatever is shown.
enum class BackupFilter { kAllRegions, kCurrentSave, kUsa, kJapan, kAsia, kEurope, kUnknownRegion };
const char* BackupFilterText(BackupFilter filter); // English; drawn through Tr
// All regions and Current save, then only the regions some backup has, in a fixed order.
std::vector<BackupFilter> BackupFilterChoices(std::span<const BackupInfo> backups);
bool BackupMatches(const BackupInfo& backup, BackupFilter filter, const DiscoveredSave& save);

struct SaveGuards {
    bool editor_dirty = false;
    bool game_active = false;
};
enum class SaveAction { kBackup, kExport, kImport, kRestore };

struct ActionState {
    bool enabled = false;
    const char* reason = ""; // English; empty when enabled
};
// Restore and Import replace the save, so they also wait for the Editor's pending changes.
ActionState ActionStateFor(SaveAction action, const DiscoveredSave* save, const SaveGuards& guards);

struct SaveOpResult {
    bool ok = false;
    bool stale = false; // the save changed on disk after it was loaded; reload before trying again
    std::string error;
    std::optional<BackupInfo> backup;
};

// Reads the save again, validates it and copies it to a new backup; the save itself is only read.
SaveOpResult BackupSave(const DiscoveredSave& save, const std::filesystem::path& backup_folder);

struct ExportPlan {
    std::filesystem::path destination; // <folder>/SAVE0.DAT
    bool exists = false;               // replacing it needs the player's confirmation
    std::string refused;               // why it cannot be exported there; empty when it can
};
// A destination inside the user savedata folder is refused: that would replace a save without its backup.
ExportPlan PlanExport(const DiscoveredSave& save, const std::filesystem::path& folder, const std::filesystem::path& user_dir);
// Copies the save byte for byte, then reads the copy back and validates it. The save itself is only read.
SaveOpResult ExportSave(const DiscoveredSave& save, const ExportPlan& plan);

// kBackup is a PS4 import of one backup .DAT (the launcher's own or a copied one): the same inspection and commit, with
// what the backup's name and .meta say shown beside it.
enum class ImportMode { kPs4, kPs3, kBackup };

struct ImportPlan {
    ImportMode mode = ImportMode::kPs4;
    ImportResult inspected;
    std::filesystem::path destination;
    std::string destination_identity;
    bool unverified_platform = false; // a Vita save: never verified against a real Dragon's Crown Vita file
    std::optional<BackupInfo> backup; // kBackup: the source backup as listed or described
    std::string refused;
    std::string refusal_detail;
};
// Inspects a source and refuses one that belongs to the other mode; nothing is written.
ImportPlan PlanImport(const std::filesystem::path& source, const DiscoveredSave& destination, ImportMode mode);
// PlanImport in kBackup mode for a backup file picked anywhere: its .meta, if any, is read beside it.
ImportPlan PlanBackupImport(const std::filesystem::path& source, const DiscoveredSave& destination);
// PlanImport in kBackup mode for a row of the Backups list, keeping the row's identity.
ImportPlan PlanBackupImport(const BackupInfo& backup, const DiscoveredSave& destination);

// The file chooser filters of an import, as (English name, patterns) pairs; the chooser adds "All files" itself. The
// first filter is the default and shows every .DAT (SAVE0.DAT, renamed saves, the launcher's backups) and every archive,
// in any letter case: Windows matches patterns without case, zenity and kdialog with it, so Linux spells both cases.
enum class ChooserPlatform { kWindows, kLinux };
std::vector<std::pair<std::string, std::string>> ImportChooserFilters(ImportMode mode, ChooserPlatform platform);
// The extensions the launcher's own chooser lists for an import, lower case: .dat for a backup, .dat and .zip otherwise.
std::vector<std::string> ImportChooserExtensions(ImportMode mode);
// Safe for the launcher log. Includes only inspection outcomes and fixed refusal text, never paths or save data.
std::string DescribeImportAttempt(const ImportPlan& plan);
// Backs up the destination before replacing it atomically and reading it back.
SaveOpResult CommitImportPlan(const ImportPlan& plan, const DiscoveredSave& destination,
                              const std::filesystem::path& backup_folder);

struct BackupListing {
    std::vector<BackupRow> shown; // every backup the filter matches, newest first; there is no display limit
    size_t total = 0;             // every backup in the folder
    size_t of_save = 0;           // the backups of the selected save
};
// Built once per change (refresh, filter, selection), never per frame: only names, sizes and small sidecars are used.
BackupListing ListBackupRows(std::span<const BackupInfo> backups, const DiscoveredSave& save, BackupFilter filter);
// Deletes one backup of `save`; any other backup, the save and the rest of the folder are left alone.
SaveOpResult DeleteSaveBackup(const BackupInfo& backup, const DiscoveredSave& save, const std::filesystem::path& backup_folder);
// Deletes the one backup chosen from the full list, of any save, if it is still listed exactly as shown.
SaveOpResult DeleteBackupRow(const BackupInfo& backup, const std::filesystem::path& backup_folder);

// Backs up the save, then replaces it with the backup. Only a backup of this very save (its valid .meta names it), still
// listed in the backup folder, is restored; any other one goes through PlanBackupImport.
SaveOpResult RestoreToSave(const BackupInfo& backup, const DiscoveredSave& destination,
                           const std::filesystem::path& backup_folder);

} // namespace dcp
