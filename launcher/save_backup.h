// Backups and the safe write path for SAVE0.DAT. A write always lands in a temporary copy first, is validated, and
// only then atomically replaces the target; the original is never modified on any failure.
#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dcp {

// What the .meta sidecar of a backup said. A backup is listed by its .DAT, so a missing or unreadable sidecar never
// hides it; only the save it came from is then unknown.
enum class BackupMeta { kValid, kMissing, kInvalid };

struct BackupInfo {
    std::filesystem::path file;    // the .DAT backup
    std::filesystem::path meta;    // the .meta sidecar; empty when there is none
    std::string title_id;          // from a valid .meta, else from the launcher's own backup name, else empty
    std::string dir_name;          // the same, for the savedata folder
    std::string original_path;
    std::string timestamp;         // "20261122-101010-123[_n]": from the .meta or the backup name, else empty
    std::string modified;          // the file's modification time, "2026-11-22 10:10:10"; used when there is no timestamp
    std::string sort_key;          // newest first: the timestamp, else the modification time in the same form
    uintmax_t size = 0;
    BackupMeta meta_state = BackupMeta::kValid;
};

// Reads one backup .DAT and the .meta beside it (same stem), without reading the save itself. Used for a file picked
// anywhere, including a backup copied from another installation. Empty when `dat` is not a regular file.
std::optional<BackupInfo> DescribeBackupFile(const std::filesystem::path& dat);

// Writes `bytes` to `target` atomically: a temporary file in the same folder is written, validated by `validate`, and
// renamed over the target. Returns an empty optional on success, or an error string. On failure the target is untouched.
std::optional<std::string> WriteSaveAtomically(const std::filesystem::path& target, std::span<const uint8_t> bytes,
                                               bool (*validate)(std::span<const uint8_t>, std::vector<std::string>&));

// Copies SAVE0.DAT at `save0_path` into the backup folder. The backup name encodes the timestamp, title id and savedata
// folder (reduced to plain tokens) and never overwrites an existing file. Returns the backup, or empty on failure.
std::optional<BackupInfo> CreateBackup(const std::filesystem::path& backup_folder, const std::filesystem::path& save0_path,
                                       std::string_view title_id, std::string_view dir_name);

// Lists every .DAT backup in a folder (any case of the extension; links are skipped), newest first. A .meta without its
// .DAT is ignored. A .DAT without a .meta, or with one over 4 KiB or with fields that are not plain tokens, is still
// listed, with meta_state saying so. Only names and small sidecars are read: no save is opened.
std::vector<BackupInfo> ListBackups(const std::filesystem::path& backup_folder);

// True when the backup's valid .meta names this save. A backup without valid metadata belongs to no save.
bool BackupBelongsTo(const BackupInfo& backup, std::string_view title_id, std::string_view dir_name);

// Restores `backup` over `save0_path`, first backing up the current file under the destination's `title_id` and
// `dir_name`. Returns an error string, empty on success.
std::optional<std::string> RestoreBackup(const BackupInfo& backup, const std::filesystem::path& save0_path,
                                         const std::filesystem::path& backup_folder, std::string_view title_id,
                                         std::string_view dir_name);

// Deletes one backup (its .DAT and its .meta) of the save `title_id` / `dir_name`. The backup must be listed by ListBackups
// in `backup_folder` with that identity; anything else is refused and nothing else is touched. Returns an error string,
// empty on success.
std::optional<std::string> DeleteBackup(const BackupInfo& backup, const std::filesystem::path& backup_folder,
                                        std::string_view title_id, std::string_view dir_name);

// Deletes the one backup the player chose from the full list, whatever save it came from. It must still be listed in
// `backup_folder` exactly as it was shown (same file, sidecar, identity, time and size); anything else is refused.
std::optional<std::string> DeleteListedBackup(const BackupInfo& backup, const std::filesystem::path& backup_folder);

} // namespace dcp
