#include "save_page_model.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <system_error>

#include "editor_model.h"
#include "save_journal.h"
#include "character_sync.h"
#include "file_browser.h"

namespace dcp {
namespace {

bool IsProTitle(std::string_view title_id) {
    return std::find(std::begin(kProTitleIds), std::end(kProTitleIds), title_id) != std::end(kProTitleIds);
}

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool SameFile(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec;
    return std::filesystem::exists(a, ec) && std::filesystem::exists(b, ec) && std::filesystem::equivalent(a, b, ec);
}

bool Inside(const std::filesystem::path& path, const std::filesystem::path& folder) {
    std::error_code ec;
    const std::filesystem::path child = std::filesystem::weakly_canonical(path, ec);
    if (ec) return false;
    const std::filesystem::path parent = std::filesystem::weakly_canonical(folder, ec);
    if (ec) return false;
    const std::filesystem::path relative = child.lexically_relative(parent);
    return !relative.empty() && *relative.begin() != "..";
}

constexpr const char* kStaleDestination = "the selected save changed on disk since it was loaded";

// The destination must still be the valid save the page loaded: an invalid or changed one is never overwritten from here.
std::optional<std::string> DestinationProblem(const DiscoveredSave& destination) {
    const SaveModel now = SaveModel::FromFile(destination.save0_path);
    if (ClassifySave(now) != SaveFileStatus::kValid) return "the selected save is no longer valid";
    if (!std::ranges::equal(now.bytes(), destination.model.bytes())) return kStaleDestination;
    return std::nullopt;
}

} // namespace

// <user>/savedata/<user id>/<title id>/<dir>.sce_sys/.dcp-journal, as src/runtime_savedata.c lays them out.
int RecoverStoppedSaves(const std::filesystem::path& user_dir, const std::function<bool()>& game_running) {
    namespace fs = std::filesystem;
    const fs::path meta_extension(".sce_sys");
    std::vector<fs::path> pending;
    std::error_code ec;
    for (fs::directory_iterator user(user_dir / "savedata", ec), end; !ec && user != end; user.increment(ec)) {
        std::error_code title_ec;
        for (fs::directory_iterator title(user->path(), title_ec); !title_ec && title != end; title.increment(title_ec)) {
            std::error_code dir_ec;
            for (fs::directory_iterator dir(title->path(), dir_ec); !dir_ec && dir != end; dir.increment(dir_ec)) {
                std::error_code probe;
                if (dir->path().extension() == meta_extension && fs::is_directory(dir->path() / SAVE_JOURNAL_DIR, probe))
                    pending.push_back(dir->path());
            }
        }
    }
    if (pending.empty() || (game_running && game_running())) return 0;
    int recovered = 0;
    for (const fs::path& meta : pending) {
        std::string meta_text, host;
        try {
            meta_text = meta.string();
            host = fs::path(meta).replace_extension().string();
        } catch (const std::exception&) {
            continue; // not representable for the C file API; the game's next mount recovers it
        }
        int restored = 0;
        if (save_journal_recover(host.c_str(), meta_text.c_str(), &restored) >= 0) ++recovered;
    }
    return recovered;
}

std::vector<DiscoveredSave> DiscoverProSaves(const std::filesystem::path& user_dir, std::string_view active_title_id) {
    std::vector<DiscoveredSave> saves = DiscoverSaves(user_dir, active_title_id);
    std::erase_if(saves, [](const DiscoveredSave& save) { return !IsProTitle(save.title_id); });
    return saves;
}

std::string SaveIdentity(const DiscoveredSave& save) {
    std::string text = save.title_id + " / " + save.dir_name;
    if (!save.region.empty()) text += " (" + save.region + ")";
    return text;
}

SaveFileStatus ClassifySave(const SaveModel& model) {
    if (model.valid()) return SaveFileStatus::kValid;
    const std::span<const uint8_t> bytes = model.bytes();
    if (bytes.empty()) return SaveFileStatus::kUnreadable;
    if (bytes.size() != kSaveFileSize) return SaveFileStatus::kWrongSize;
    const uint32_t magic = uint32_t(bytes[kSaveMagicOffset]) | uint32_t(bytes[kSaveMagicOffset + 1]) << 8 |
                           uint32_t(bytes[kSaveMagicOffset + 2]) << 16 | uint32_t(bytes[kSaveMagicOffset + 3]) << 24;
    if (magic != kSaveMagic) return SaveFileStatus::kNotDragonsCrown;
    return SaveFileStatus::kBadCrc;
}

const char* SaveStatusText(SaveFileStatus status) {
    switch (status) {
    case SaveFileStatus::kValid: return "Valid";
    case SaveFileStatus::kUnreadable: return "Unreadable";
    case SaveFileStatus::kWrongSize: return "Invalid: wrong file size";
    case SaveFileStatus::kNotDragonsCrown: return "Invalid: not a Dragon's Crown save";
    case SaveFileStatus::kBadCrc: return "Corrupt: CRC mismatch";
    }
    return "Unreadable";
}

const char* CrcStatusText(SaveFileStatus status) {
    switch (status) {
    case SaveFileStatus::kValid: return "Valid";
    case SaveFileStatus::kBadCrc: return "Invalid";
    default: return "Not checked";
    }
}

SaveOverview DescribeOverview(const DiscoveredSave& save) {
    SaveOverview overview;
    const TitleInfo* info = ProTitleInfo(save.title_id);
    overview.platform = info ? std::string(info->platform) : std::string("Unknown");
    overview.region = save.region.empty() ? std::string("Unknown") : save.region;
    overview.title_id = save.title_id;
    overview.save_name = save.dir_name;
    overview.status = ClassifySave(save.model);
    overview.modified = ModifiedTimeText(save.modified);
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(save.save0_path, ec);
    overview.size = ec ? std::string("Unknown") : FormatSize(size);
    overview.current = save.current;
    for (const SlotOverview& slot : DescribeSlots(save.model)) {
        overview.populated_slots += slot.empty() ? 0 : 1;
        overview.characters += int(slot.characters.size());
    }
    return overview;
}

std::vector<SlotOverview> DescribeSlots(const SaveModel& model) {
    std::vector<SlotOverview> slots;
    if (!model.valid()) return slots;
    for (size_t index = 0; index < kDataSlotCount; ++index) {
        const DataSlotView& view = model.slots()[index];
        SlotOverview slot;
        slot.name = DataSlotName(int(index));
        slot.gold = view.gold;
        for (const CharacterView& character : view.characters) {
            if (!character.present) continue;
            slot.characters.push_back({character.name, character.klass, SaveModel::DisplayedLevel(character.level_stored)});
        }
        slots.push_back(std::move(slot));
    }
    return slots;
}

std::string BackupTimeText(std::string_view timestamp) {
    const auto digits = [&](size_t from, size_t count) {
        return timestamp.size() >= from + count &&
               std::all_of(timestamp.begin() + from, timestamp.begin() + from + count, [](char ch) { return ch >= '0' && ch <= '9'; });
    };
    if (!digits(0, 8) || timestamp.size() < 15 || timestamp[8] != '-' || !digits(9, 6)) return std::string(timestamp);
    const std::string_view t = timestamp;
    return std::string(t.substr(0, 4)) + "-" + std::string(t.substr(4, 2)) + "-" + std::string(t.substr(6, 2)) + " " +
           std::string(t.substr(9, 2)) + ":" + std::string(t.substr(11, 2)) + ":" + std::string(t.substr(13, 2));
}

std::string BackupRegion(const BackupInfo& backup) {
    const TitleInfo* info = ProTitleInfo(backup.title_id);
    return info ? std::string(info->region) : std::string();
}

namespace {

bool BelongsTo(const BackupInfo& backup, const DiscoveredSave& save) {
    return BackupBelongsTo(backup, save.title_id, save.dir_name);
}

BackupRow RowOf(const BackupInfo& backup, const DiscoveredSave& save) {
    BackupRow row;
    row.info = backup;
    row.when = !backup.timestamp.empty() ? BackupTimeText(backup.timestamp)
               : !backup.modified.empty() ? backup.modified
                                          : std::string("Unknown");
    row.size = FormatSize(backup.size);
    row.region = BackupRegion(backup);
    row.of_save = BelongsTo(backup, save);
    return row;
}

void NumberRepeatedTimes(std::vector<BackupRow>& rows) {
    std::map<std::string, int> seen;
    for (BackupRow& row : rows) {
        if (const int count = ++seen[row.when]; count > 1) row.when += " (" + std::to_string(count) + ")";
    }
}

constexpr BackupFilter kRegionFilters[] = {BackupFilter::kUsa, BackupFilter::kJapan, BackupFilter::kAsia, BackupFilter::kEurope,
                                           BackupFilter::kUnknownRegion};

} // namespace

std::vector<BackupRow> BackupsOfSave(std::span<const BackupInfo> backups, const DiscoveredSave& save) {
    std::vector<BackupRow> rows;
    for (const BackupInfo& backup : backups) {
        if (BelongsTo(backup, save)) rows.push_back(RowOf(backup, save));
    }
    NumberRepeatedTimes(rows);
    return rows;
}

const char* BackupFilterText(BackupFilter filter) {
    switch (filter) {
    case BackupFilter::kAllRegions: return "All regions";
    case BackupFilter::kCurrentSave: return "Current save";
    case BackupFilter::kUsa: return "USA";
    case BackupFilter::kJapan: return "Japan";
    case BackupFilter::kAsia: return "Asia/Hong Kong";
    case BackupFilter::kEurope: return "Europe";
    case BackupFilter::kUnknownRegion: return "Unknown region";
    }
    return "All regions";
}

bool BackupMatches(const BackupInfo& backup, BackupFilter filter, const DiscoveredSave& save) {
    switch (filter) {
    case BackupFilter::kAllRegions: return true;
    case BackupFilter::kCurrentSave: return BelongsTo(backup, save);
    case BackupFilter::kUnknownRegion: return BackupRegion(backup).empty();
    default: return BackupRegion(backup) == BackupFilterText(filter);
    }
}

std::vector<BackupFilter> BackupFilterChoices(std::span<const BackupInfo> backups) {
    std::vector<BackupFilter> choices = {BackupFilter::kAllRegions, BackupFilter::kCurrentSave};
    std::vector<std::string> regions;
    for (const BackupInfo& backup : backups) {
        std::string region = BackupRegion(backup);
        if (std::find(regions.begin(), regions.end(), region) == regions.end()) regions.push_back(std::move(region));
    }
    for (const BackupFilter filter : kRegionFilters) {
        const std::string region = filter == BackupFilter::kUnknownRegion ? std::string() : std::string(BackupFilterText(filter));
        if (std::find(regions.begin(), regions.end(), region) != regions.end()) choices.push_back(filter);
    }
    return choices;
}

BackupListing ListBackupRows(std::span<const BackupInfo> backups, const DiscoveredSave& save, BackupFilter filter) {
    BackupListing listing;
    listing.total = backups.size();
    for (const BackupInfo& backup : backups) {
        listing.of_save += BelongsTo(backup, save) ? 1 : 0;
        if (BackupMatches(backup, filter, save)) listing.shown.push_back(RowOf(backup, save));
    }
    NumberRepeatedTimes(listing.shown);
    return listing;
}

ActionState ActionStateFor(SaveAction action, const DiscoveredSave* save, const SaveGuards& guards) {
    if (!save) return {false, "No save is selected."};
    if (guards.game_active) return {false, "The game is starting. Saves cannot be changed now."};
    if (ClassifySave(save->model) != SaveFileStatus::kValid) {
        return {false, "This save is not valid, so it cannot be backed up, exported or replaced from here."};
    }
    const bool replaces = action == SaveAction::kImport || action == SaveAction::kRestore;
    if (replaces && guards.editor_dirty) {
        return {false, "The Editor has unapplied changes. Apply or discard them on the Editor page before you import or restore a save."};
    }
    return {true, ""};
}

SaveOpResult BackupSave(const DiscoveredSave& save, const std::filesystem::path& backup_folder) {
    SaveOpResult result;
    std::vector<uint8_t> bytes;
    std::vector<std::string> problems;
    if (!ReadFileBytes(save.save0_path, bytes) || !ValidateSave(bytes, problems)) {
        result.error = "the save is not valid";
        return result;
    }
    const auto user = character_sync::UserRootOfSave(save.save0_path);
    if (!user.empty() && !character_sync::PrepareReplacement(user, save, bytes, true)) {
        result.error = "could not record the character identities for the backup";
        return result;
    }
    result.backup = CreateBackup(backup_folder, save.save0_path, save.title_id, save.dir_name);
    if (!result.backup) {
        result.error = "could not create the backup";
        return result;
    }
    std::vector<uint8_t> copy;
    if (!ReadFileBytes(result.backup->file, copy) || copy != bytes) {
        result.error = "the backup did not read back identically";
        return result;
    }
    result.ok = true;
    return result;
}

ExportPlan PlanExport(const DiscoveredSave& save, const std::filesystem::path& folder, const std::filesystem::path& user_dir) {
    ExportPlan plan;
    std::error_code ec;
    if (folder.empty() || !std::filesystem::is_directory(folder, ec)) {
        plan.refused = "Choose an existing folder.";
        return plan;
    }
    plan.destination = folder / "SAVE0.DAT";
    if (SameFile(plan.destination, save.save0_path)) {
        plan.refused = "That is the selected save itself. Choose another folder.";
        return plan;
    }
    if (Inside(folder, user_dir / std::string(kSavedataFolder))) {
        plan.refused = "Exporting into the launcher's savedata folder would replace a save without a backup. Use Import instead.";
        return plan;
    }
    if (std::filesystem::is_directory(plan.destination, ec)) {
        plan.refused = "That folder holds a folder named SAVE0.DAT. Choose another folder.";
        return plan;
    }
    plan.exists = std::filesystem::exists(plan.destination, ec);
    return plan;
}

SaveOpResult ExportSave(const DiscoveredSave& save, const ExportPlan& plan) {
    SaveOpResult result;
    if (!plan.refused.empty() || plan.destination.empty()) {
        result.error = "the export destination was refused";
        return result;
    }
    std::vector<uint8_t> bytes;
    std::vector<std::string> problems;
    if (!ReadFileBytes(save.save0_path, bytes) || !ValidateSave(bytes, problems)) {
        result.error = "the save is not valid";
        return result;
    }
    if (std::optional<std::string> error = WriteSaveAtomically(plan.destination, bytes, ValidateSave)) {
        result.error = *error;
        return result;
    }
    std::vector<uint8_t> copy;
    problems.clear();
    if (!ReadFileBytes(plan.destination, copy) || copy != bytes || !ValidateSave(copy, problems)) {
        result.error = "the exported copy did not read back identically";
        return result;
    }
    result.ok = true;
    return result;
}

namespace {

const char* WrongModeReason(const ImportResult& found, ImportMode mode) {
    const bool ps3 = found.platform == "PS3";
    if (mode == ImportMode::kPs4 || mode == ImportMode::kBackup) return ps3 ? "This is a PS3 save. Use Import PS3 save." : "";
    if (ps3 || found.block != ImportBlock::kNone) return "";
    return found.platform == "Vita" ? "This is a PS Vita save, not a PS3 save. Use Import PS4 save."
                                    : "This is a Dragon's Crown Pro save. Use Import PS4 save.";
}

} // namespace

ImportPlan PlanImport(const std::filesystem::path& source, const DiscoveredSave& destination, ImportMode mode) {
    ImportPlan plan;
    plan.mode = mode;
    plan.inspected = InspectImport(source);
    plan.destination = destination.save0_path;
    plan.destination_identity = SaveIdentity(destination);
    plan.unverified_platform = plan.inspected.platform == "Vita";
    if (const std::string wrong = WrongModeReason(plan.inspected, mode); !wrong.empty()) {
        plan.refused = wrong;
    } else if (plan.inspected.block != ImportBlock::kNone || !plan.inspected.valid) {
        const ImportBlock block = plan.inspected.block;
        if (mode == ImportMode::kPs3 && block == ImportBlock::kInvalidSave && plan.inspected.platform.empty()) {
            plan.refused = "SAVE0.DAT could not be identified as a supported Dragon's Crown PS3 save.";
            return plan;
        }
        plan.refused = ImportBlockText(block);
        if (plan.refused.empty()) plan.refused = "This is not a valid Dragon's Crown Pro SAVE0.DAT.";
        const bool detailed = block == ImportBlock::kInvalidSave || block == ImportBlock::kPs3PfdInvalid ||
                              block == ImportBlock::kPs3BadSize || block == ImportBlock::kPs3UnsupportedLayout;
        if (detailed && !plan.inspected.errors.empty()) {
            plan.refusal_detail = plan.inspected.errors.front();
        }
    } else if (SameFile(plan.inspected.file, destination.save0_path)) {
        plan.refused = "the source is the selected save itself";
    } else if (std::ranges::equal(plan.inspected.bytes, destination.model.bytes())) {
        plan.refused = "the source is identical to the selected save";
    }
    return plan;
}

ImportPlan PlanBackupImport(const std::filesystem::path& source, const DiscoveredSave& destination) {
    ImportPlan plan = PlanImport(source, destination, ImportMode::kBackup);
    // Only a single file is a backup; a folder or an archive has no backup information of its own.
    if (plan.inspected.source == ImportSource::kSaveFile) plan.backup = DescribeBackupFile(source);
    return plan;
}

ImportPlan PlanBackupImport(const BackupInfo& backup, const DiscoveredSave& destination) {
    ImportPlan plan = PlanImport(backup.file, destination, ImportMode::kBackup);
    plan.backup = backup;
    if (plan.inspected.source != ImportSource::kSaveFile && plan.refused.empty()) {
        plan.refused = "This backup is not a single save file.";
    }
    return plan;
}

std::vector<std::pair<std::string, std::string>> ImportChooserFilters(ImportMode mode, ChooserPlatform platform) {
    const bool windows = platform == ChooserPlatform::kWindows;
    const std::string dat = windows ? "*.dat" : "*.[dD][aA][tT]";
    const std::string zip = windows ? "*.zip" : "*.[zZ][iI][pP]";
    const std::string rar = windows ? "*.rar" : "*.[rR][aA][rR]";
    const std::string separator = windows ? ";" : " ";
    if (mode == ImportMode::kBackup) return {{"Save backup (.DAT)", dat}};
    return {{"Dragon's Crown save or archive (.DAT, ZIP)", dat + separator + zip + separator + rar},
            {"Dragon's Crown save (.DAT)", dat},
            {"Save archive (ZIP, RAR)", zip + separator + rar}};
}

std::vector<std::string> ImportChooserExtensions(ImportMode mode) {
    if (mode == ImportMode::kBackup) return {".dat"};
    return {".dat", ".zip", ".rar"};
}

namespace {

const char* ImportSourceKey(ImportSource source) {
    switch (source) {
    case ImportSource::kSaveFile: return "file";
    case ImportSource::kFolder: return "folder";
    case ImportSource::kZip: return "zip";
    case ImportSource::kRar: return "rar";
    }
    return "unknown";
}

const char* PlaintextStatusKey(Ps3PlaintextStatus status) {
    switch (status) {
    case Ps3PlaintextStatus::kNotChecked: return "not-checked";
    case Ps3PlaintextStatus::kBadSize: return "bad-size";
    case Ps3PlaintextStatus::kBadMagic: return "bad-header";
    case Ps3PlaintextStatus::kBadChecksum: return "bad-checksum";
    case Ps3PlaintextStatus::kValid: return "valid";
    }
    return "unknown";
}

const char* ConversionKey(Ps3Conversion status) {
    switch (status) {
    case Ps3Conversion::kNotAttempted: return "not-attempted";
    case Ps3Conversion::kUnsupportedLayout: return "unsupported-layout";
    case Ps3Conversion::kInvalidProOutput: return "invalid-pro-output";
    case Ps3Conversion::kConverted: return "pro-validated";
    }
    return "unknown";
}

} // namespace

std::string DescribeImportAttempt(const ImportPlan& plan) {
    const ImportResult& found = plan.inspected;
    const char* decryption = "not-attempted";
    if (found.ps3_input == Ps3PlaintextStatus::kValid) decryption = "not-needed";
    else if (found.block == ImportBlock::kPs3NeedsPfd) decryption = "missing-pfd-if-encrypted";
    else if (found.ps3_decryption) decryption = *found.ps3_decryption == Ps3Status::kOk ? "succeeded" : "failed";
    const Ps3PlaintextStatus plain = found.ps3_decrypted != Ps3PlaintextStatus::kNotChecked ? found.ps3_decrypted : found.ps3_input;
    const char* crc = plain == Ps3PlaintextStatus::kValid ? "passed" : plain == Ps3PlaintextStatus::kBadChecksum ? "failed" : "not-checked";
    const auto presence = [&](bool present) { return found.source_save_size ? (present ? "present" : "absent") : "unknown"; };
    std::string line = "preview mode=";
    line += plan.mode == ImportMode::kPs3 ? "ps3" : plan.mode == ImportMode::kBackup ? "backup" : "ps4";
    if (plan.backup) {
        const char* meta = plan.backup->meta_state == BackupMeta::kValid     ? "valid"
                           : plan.backup->meta_state == BackupMeta::kMissing ? "missing"
                                                                             : "invalid";
        line += std::string(" backup_meta=") + meta + " backup_title_id=" + (plan.backup->title_id.empty() ? "unknown" : plan.backup->title_id);
    }
    line += std::string(" source=") + ImportSourceKey(found.source) + " candidates=" + std::to_string(found.candidates);
    line += " platform=" + (found.platform.empty() ? "unknown" : found.platform);
    line += " title_id=" + (found.title_id.empty() ? "unknown" : found.title_id);
    line += " save0_size=" + (found.source_save_size ? std::to_string(*found.source_save_size) : "unknown");
    line += std::string(" param_sfo=") + presence(found.has_param_sfo) + " param_pfd=" + presence(found.has_param_pfd);
    line += std::string(" plaintext=") + PlaintextStatusKey(found.ps3_input) + " decrypted_plaintext=" + PlaintextStatusKey(found.ps3_decrypted);
    line += std::string(" ps3_crc=") + crc + " layout_version=" + (found.ps3_layout_version ? std::to_string(*found.ps3_layout_version) : "unknown");
    if (found.ps3_layout_check != Ps3LayoutCheck::kNotChecked) line += std::string(" layout_check=") + Ps3LayoutCheckKey(found.ps3_layout_check);
    line += std::string(" decryption=") + decryption + " conversion=" + ConversionKey(found.ps3_conversion);
    if (found.ps3_decryption == Ps3Status::kOk) line += " pfd_hash=passed";
    if (found.ps3_decryption == Ps3Status::kHashMismatch) line += " pfd_hash=failed";
    line += plan.refused.empty() ? " result=ready" : " result=refused";
    if (!plan.refused.empty()) line += " reason=" + plan.refused;
    if (found.block != ImportBlock::kNone && plan.refused != ImportBlockText(found.block)) {
        line += std::string(" validation_reason=") + ImportBlockText(found.block);
    }
    if (found.ps3_decryption && *found.ps3_decryption != Ps3Status::kOk) {
        line += std::string(" decryption_detail=") + Ps3StatusText(*found.ps3_decryption);
    }
    return line;
}

SaveOpResult CommitImportPlan(const ImportPlan& plan, const DiscoveredSave& destination,
                              const std::filesystem::path& backup_folder) {
    SaveOpResult result;
    if (!plan.refused.empty() || plan.destination != destination.save0_path) {
        result.error = plan.refused.empty() ? "the import was planned for another save" : plan.refused;
        return result;
    }
    if (std::optional<std::string> problem = DestinationProblem(destination)) {
        result.error = *problem;
        result.stale = *problem == kStaleDestination;
        return result;
    }
    const auto user = character_sync::UserRootOfSave(destination.save0_path);
    if (!user.empty() && !character_sync::PrepareReplacement(user, destination, plan.inspected.bytes)) {
        result.error = "could not record the character identities before importing the save";
        return result;
    }
    if (std::optional<std::string> error =
            CommitImport(plan.inspected, destination.save0_path, backup_folder, destination.title_id, destination.dir_name)) {
        result.error = *error;
        return result;
    }
    result.ok = true;
    return result;
}

SaveOpResult DeleteSaveBackup(const BackupInfo& backup, const DiscoveredSave& save, const std::filesystem::path& backup_folder) {
    SaveOpResult result;
    if (std::optional<std::string> error = DeleteBackup(backup, backup_folder, save.title_id, save.dir_name)) {
        result.error = *error;
        return result;
    }
    result.ok = true;
    return result;
}

SaveOpResult DeleteBackupRow(const BackupInfo& backup, const std::filesystem::path& backup_folder) {
    SaveOpResult result;
    if (std::optional<std::string> error = DeleteListedBackup(backup, backup_folder)) {
        result.error = *error;
        return result;
    }
    result.ok = true;
    return result;
}

SaveOpResult RestoreToSave(const BackupInfo& backup, const DiscoveredSave& destination,
                           const std::filesystem::path& backup_folder) {
    SaveOpResult result;
    // A restore puts a save back where it came from; a backup of any other save is imported, with its own preview.
    if (!BelongsTo(backup, destination)) {
        result.error = "this backup belongs to another save; import it instead";
        return result;
    }
    const std::vector<BackupInfo> listed = ListBackups(backup_folder);
    const bool still_listed = std::any_of(listed.begin(), listed.end(), [&](const BackupInfo& info) {
        return SameFile(info.file, backup.file) && BelongsTo(info, destination) && info.timestamp == backup.timestamp;
    });
    if (!still_listed) {
        result.error = "the backup is no longer in the backup folder";
        return result;
    }
    if (std::optional<std::string> problem = DestinationProblem(destination)) {
        result.error = *problem;
        result.stale = *problem == kStaleDestination;
        return result;
    }
    const auto user = character_sync::UserRootOfSave(destination.save0_path);
    if (!user.empty()) {
        const SaveModel restored = SaveModel::FromFile(backup.file);
        if (!restored.valid() || !character_sync::PrepareReplacement(user, destination, restored.bytes())) {
            result.error = "could not record the character identities before restoring the save";
            return result;
        }
    }
    if (std::optional<std::string> error =
            RestoreBackup(backup, destination.save0_path, backup_folder, destination.title_id, destination.dir_name)) {
        result.error = *error;
        return result;
    }
    result.ok = true;
    return result;
}

} // namespace dcp
