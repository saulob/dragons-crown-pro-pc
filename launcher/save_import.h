// Import of a SAVE0.DAT into a Pro savedata folder. Supported PS3 saves are converted and validated in memory, with
// PARAM.PFD used only for decryption. PS4 and Vita saves that pass the Pro checks are copied byte for byte.
#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "save_ps3.h"
#include "save_ps3_layout.h"
#include "save_zip.h"

namespace dcp {

enum class ImportSource { kSaveFile, kFolder, kZip, kRar };
enum class Ps3Conversion { kNotAttempted, kUnsupportedLayout, kInvalidProOutput, kConverted };

enum class ImportBlock {
    kNone,
    kUnreadable,
    kTooLarge,
    kNoSave,
    kAmbiguous,
    kRarArchive,
    kArchiveInvalid,
    kArchiveUnsafe,
    kArchiveLimits,
    kArchiveEncrypted,
    kPs3NeedsPfd,
    kPs3PfdInvalid,
    kPs3UnknownTitle,
    kPs3HashMismatch,
    kPs3Undecryptable,
    kPs3BadSize,
    kPs3BadChecksum,
    kPs3BadHeader,
    kPs3UnsupportedLayout,
    kPs3InvalidProOutput,
    kEncryptedVita,
    kInvalidSave,
    kSeveralSaveFiles, // no SAVE0.DAT, and more than one other .DAT to choose from
};

// The English reason shown to the player; empty for kNone.
const char* ImportBlockText(ImportBlock block);

struct ImportResult {
    bool valid = false;
    ImportBlock block = ImportBlock::kNone;
    ImportSource source = ImportSource::kSaveFile;
    std::vector<std::string> errors;
    std::filesystem::path file; // the SAVE0.DAT that was read, or the archive holding it
    std::string entry;          // the path inside an archive
    std::string title_id;       // "" when none is recognized
    std::string platform;       // "PS4", "Vita", "PS3", or "" when unknown
    std::string region;         // "" when unknown
    std::string detected;       // one-line description for the confirmation dialog
    std::string format;         // what the SAVE0.DAT is, in English
    bool conversion_required = false;
    bool encrypted = false;    // for PS3, set only after successful decryption
    bool has_param_sfo = false;
    bool has_param_pfd = false;
    std::optional<size_t> source_save_size;
    Ps3PlaintextStatus ps3_input = Ps3PlaintextStatus::kNotChecked;
    std::optional<Ps3Status> ps3_decryption;
    Ps3PlaintextStatus ps3_decrypted = Ps3PlaintextStatus::kNotChecked;
    std::optional<uint32_t> ps3_layout_version;
    Ps3LayoutCheck ps3_layout_check = Ps3LayoutCheck::kNotChecked;
    Ps3Conversion ps3_conversion = Ps3Conversion::kNotAttempted;
    int candidates = 0;         // SAVE0.DAT files found in a folder or archive
    int data_slots = 0;
    int characters = 0;
    std::vector<uint8_t> bytes;
};

// Inspects a picked path (a SAVE0.DAT, a folder, or a ZIP or RAR archive) without writing anything. A picked file is
// judged by its content whatever its name. A folder or archive without a SAVE0.DAT falls back to its one other .DAT (at
// the top of a folder, anywhere in an archive); several different ones are refused rather than guessed between.
ImportResult InspectImport(const std::filesystem::path& source);

// The same inspection over a ZIP already in memory; `name` is only shown.
ImportResult InspectZip(std::span<const uint8_t> zip, const std::filesystem::path& name, const ZipLimits& limits = {});

// Writes a previously inspected import over `dest_save0_path`: the destination is backed up first (under `title_id` and
// `dir_name`), then replaced atomically and read back. Returns an error string, empty on success.
std::optional<std::string> CommitImport(const ImportResult& import, const std::filesystem::path& dest_save0_path,
                                        const std::filesystem::path& backup_folder, std::string_view title_id,
                                        std::string_view dir_name);

// Recognizes a Dragon's Crown PS Vita or PS3 title id; returns its platform or "" when unknown.
const char* ImportPlatformOf(std::string_view title_id);
std::string ImportRegionOf(std::string_view title_id);

// Shannon entropy of the bytes, 0..8 bits per byte.
double ByteEntropy(std::span<const uint8_t> bytes);

} // namespace dcp
