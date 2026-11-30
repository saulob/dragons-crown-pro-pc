#include "save_edit.h"

#include <algorithm>
#include <fstream>
#include <iterator>

#include "inventory_data.h"
#include "save_backup.h"

namespace dcp {

std::vector<std::string> DescribeColorChanges(const DiscoveredSave& save, const SaveModel& before, const SaveModel& after) {
    std::vector<std::string> lines;
    for (size_t slot = 0; slot < kDataSlotCount; ++slot) {
        for (size_t index = 0; index < kCharacterCount; ++index) {
            const CharacterView& old_view = before.slots()[slot].characters[index];
            const CharacterView& new_view = after.slots()[slot].characters[index];
            if (new_view.present && old_view.color != new_view.color) {
                lines.push_back(save.title_id + " DATA " + std::to_string(slot + 1) + " slot " + std::to_string(index + 1) +
                                " " + std::string(ClassName(new_view.klass)) + " " + new_view.name + " native colour " +
                                std::to_string(old_view.color) + " -> " + std::to_string(new_view.color));
            }
        }
    }
    return lines;
}

SaveEdit::SaveEdit(DiscoveredSave save, std::filesystem::path backup_folder)
    : save_(std::move(save)), working_(save_.model), backup_folder_(std::move(backup_folder)) {}

bool SaveEdit::dirty() const {
    return !std::ranges::equal(working_.bytes(), save_.model.bytes());
}

void SaveEdit::Discard() {
    working_ = save_.model;
}

std::optional<InvalidAppearance> SaveEdit::FirstInvalidAppearance() const {
    for (size_t slot = 0; slot < kDataSlotCount; ++slot) {
        for (const CharacterView& character : working_.slots()[slot].characters) {
            if (character.present && !character.color_valid()) {
                return InvalidAppearance{int(slot), character.slot, character.name, character.color};
            }
        }
    }
    return std::nullopt;
}

SaveEdit::Result SaveEdit::Apply() {
    detail_.clear();
    if (!dirty()) {
        return Result::kNothingToApply;
    }
    if (FirstInvalidAppearance()) {
        return Result::kInvalidAppearance;
    }
    for (size_t slot = 0; slot < kDataSlotCount; ++slot) {
        for (size_t index = 0; index < kCharacterCount; ++index) {
            const CharacterView& before = save_.model.slots()[slot].characters[index];
            const CharacterView& after = working_.slots()[slot].characters[index];
            const bool hp_edited = before.hp_current != after.hp_current || before.hp_max != after.hp_max;
            if (after.present && hp_edited && after.hp_current > after.hp_max) {
                detail_ = "the current HP of a character is above its maximum HP";
                return Result::kInvalidHp;
            }
        }
    }
    if (std::string error; !ValidateItemChanges(save_.model.bytes(), working_.bytes(), error)) {
        detail_ = std::move(error);
        return Result::kInvalidInventory;
    }
    const std::vector<uint8_t> serialized = working_.Serialize();
    std::vector<std::string> problems;
    if (!ValidateSave(serialized, problems)) {
        detail_ = problems.empty() ? std::string("invalid save") : problems.front();
        return Result::kInvalidSave;
    }
    const SaveModel on_disk = SaveModel::FromFile(save_.save0_path);
    if (!std::ranges::equal(on_disk.bytes(), save_.model.bytes())) {
        detail_ = "the save changed on disk since it was loaded";
        return Result::kStale;
    }
    if (!CreateBackup(backup_folder_, save_.save0_path, save_.title_id, save_.dir_name)) {
        return Result::kBackupFailed;
    }
    const auto user = character_sync::UserRootOfSave(save_.save0_path);
    if (!user.empty() && !character_sync::PrepareReplacement(user, save_, serialized, true)) {
        detail_ = "could not record the character identities before replacing the save";
        return Result::kWriteFailed;
    }
    if (const std::optional<std::string> error = WriteSaveAtomically(save_.save0_path, serialized, ValidateSave)) {
        detail_ = *error;
        return Result::kWriteFailed;
    }
    SaveModel reread = SaveModel::FromFile(save_.save0_path);
    if (!reread.valid() || !std::ranges::equal(reread.bytes(), serialized)) {
        detail_ = "the written save did not read back identically";
        return Result::kWriteFailed;
    }
    save_.model = std::move(reread);
    std::error_code time_error;
    save_.modified = std::filesystem::last_write_time(save_.save0_path, time_error);
    working_ = save_.model;
    return Result::kApplied;
}

namespace {

// The file's bytes before Apply; nothing when it is missing or is not a readable regular file (a folder in its place: on
// Linux an ifstream opens a folder and throws on the first read). The stores refuse to write over such a path anyway.
std::optional<std::vector<uint8_t>> Snapshot(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return std::nullopt;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) return std::nullopt;
    return bytes;
}

bool Restore(const std::filesystem::path& path, const std::optional<std::vector<uint8_t>>& previous) {
    std::error_code ec;
    if (!previous) {
        if (std::filesystem::is_regular_file(path, ec)) std::filesystem::remove(path, ec); // never a folder
        return !std::filesystem::is_regular_file(path, ec);
    }
    return RestoreCustomStoreBytes(path, *previous); // byte for byte: even a file this build could not read goes back as it was
}

bool RestoreOverrides(const std::filesystem::path& path, const std::optional<std::vector<uint8_t>>& previous) {
    std::error_code ec;
    if (!previous) {
        std::filesystem::remove(path, ec);
        return !std::filesystem::exists(path, ec);
    }
    CharacterOverrideStore store(path);
    return store.Parse(*previous) && store.Save();
}

} // namespace

ApplyOutcome ApplyAll(SaveEdit* edit, const CustomStore& working, CustomStore& saved,
                      const CharacterOverrideStore* override_working, CharacterOverrideStore* override_saved,
                      const IntegrityTarget* integrity) {
    ApplyOutcome outcome;
    const bool custom_dirty = !(working == saved);
    const bool override_dirty = override_working && override_saved && !(*override_working == *override_saved);
    std::vector<std::string> scopes;
    if (integrity && edit && edit->dirty()) {
        if (character_sync::UserRootOfSave(edit->save().save0_path).empty()) {
            scopes = GameplayEditScopes(edit->persisted(), edit->working());
        } else {
            const auto saves = DiscoverSaves(integrity->user_dir, "");
            const character_sync::CharacterIds ids(integrity->user_dir, saves);
            if (!ids.ready()) {
                outcome.integrity_failed = true;
                return outcome;
            }
            scopes = GameplayEditScopes(edit->persisted(), edit->working(),
                [&](const CharacterView& character) { return ids.Published(edit->save(), character); });
        }
    }
    const bool gameplay = !scopes.empty();
    const std::optional<std::vector<uint8_t>> prev_custom = custom_dirty ? Snapshot(saved.path()) : std::nullopt;
    const std::optional<std::vector<uint8_t>> prev_override =
        override_dirty ? Snapshot(override_saved->path()) : std::nullopt;
    std::vector<AddedMark> added_integrity;
    auto rollback = [&]() {
        bool ok = true;
        if (outcome.custom_written) {
            ok &= Restore(saved.path(), prev_custom);
            outcome.custom_written = false;
            // The looks file is again what it was before this Apply (or, if putting it back failed, what was written):
            // both stores learn its real state from the disk, so a recovered or unreadable file is never taken for one
            // this build wrote, and the next Apply keeps its copy and its checks.
            const std::filesystem::path copy = working.report().copy;
            working.RefreshFileState(copy);
            saved.RefreshFileState(copy);
        }
        if (outcome.override_written) {
            ok &= RestoreOverrides(override_saved->path(), prev_override);
            outcome.override_written = false;
        }
        if (outcome.integrity_marked) {
            // Only the bits this Apply added: the Apply never happened. Marks the game wrote meanwhile stay.
            ok &= UnmarkIntegrityScopes(integrity->user_dir, integrity->key, added_integrity);
            outcome.integrity_marked = false;
        }
        outcome.rolled_back = ok;
    };
    const auto undo = [&]() {
        if (outcome.custom_written || outcome.override_written || outcome.integrity_marked) rollback();
    };
    if (gameplay) {
        const MarkResult marked =
            MarkIntegrityScopes(integrity->user_dir, integrity->key, scopes, kIntegrityInventoryEditorUsed, nullptr, &added_integrity);
        if (marked == MarkResult::kFailed) {
            outcome.integrity_failed = true;
            return outcome;
        }
        outcome.integrity_marked = marked == MarkResult::kMarked;
    }
    if (custom_dirty) {
        if (!working.Save()) {
            outcome.custom_failed = true;
            undo();
            return outcome;
        }
        outcome.custom_written = true;
    }
    if (override_dirty) {
        if (!override_working->Save()) {
            outcome.override_failed = true;
            undo();
            return outcome;
        }
        outcome.override_written = true;
    }
    if (edit && edit->dirty()) {
        outcome.save = edit->Apply();
        if (outcome.save != SaveEdit::Result::kApplied) {
            undo();
            return outcome;
        }
    }
    if (custom_dirty) {
        CustomStore reread(saved.path());
        if (reread.Load() && reread == working) {
            saved = working; // its file state too: a recovered store is now one this build wrote
        } else {
            outcome.custom_failed = true;
        }
    }
    if (override_dirty) {
        CharacterOverrideStore reread(override_saved->path());
        if (reread.Load() && reread == *override_working) {
            *override_saved = *override_working;
        } else {
            outcome.override_failed = true;
        }
    }
    return outcome;
}

} // namespace dcp
