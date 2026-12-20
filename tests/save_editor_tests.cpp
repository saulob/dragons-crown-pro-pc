// Focused tests for the Editor's SAVE0.DAT handling (CRC32, validation, parsing, editing, writing, backups, imports, the
// native colour field), the appearance sidecar, and the FMBS/FTX/BC7 character art path. Synthetic saves are built in
// memory; real saves and the installed game, when present under the source tree, are only read (saves via a temporary
// copy). No window, no game.
#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <memory>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <random>
#include <set>
#include <span>
#include <tuple>
#include <cstring>

#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include <atomic>
#include <stdexcept>
#include <chrono>
#include <thread>
#include <future>

#include "appearance_custom.h"
#include "appearance_hooks.h"
#include "appearance_loader.h"
#include "appearance_runtime.h"
#include "appearance_store_fixture.h"
#include "build_scan.h"
#include "character_art.h"
#include "character_highlight.h"
#include "cpk_fixture.h"
#include "cpk_patch.h"
#include "dcp_launcher.h"
#include "editor_model.h"
#include "fighter_horns.h"
#include "game_mbs.h"
#include "game_profile.h"
#include "game_texture.h"
#include "localization/ui_text.h"
#include "project_sheets.h"
#include "save_backup.h"
#include "save_data.h"
#include "save_discovery.h"
#include "save_edit.h"
#include "save_import.h"
#include "sprite_render.h"
#include "test_progress.h"
#include "test_shards.h"
#include "trg/layout.h"
#include "wizard_hood.h"
#include "private_temp.h"

namespace fs = std::filesystem;
using namespace dcp;

namespace {

std::atomic<int> g_checks{0};
int g_failures = 0;

void Check(bool condition, const char* what, int line) {
    g_checks.fetch_add(1, std::memory_order_relaxed);
    if (!condition) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) Check((condition), #condition, __LINE__)

// Region maps learned once per run, shared by the units that only use them. TestRealCustom learns and publishes them.
fs::path g_region_store;

void CopyRegionFiles(const fs::path& from, const fs::path& to, CharacterClass klass) {
    std::error_code ec;
    fs::create_directories(to, ec);
    const std::string mark = "_" + std::string(ClassName(klass)) + "_";
    for (const auto& entry : fs::directory_iterator(from, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.find(mark) == std::string::npos || name.size() < 4 || name.substr(name.size() - 4) != ".bin" || fs::exists(to / name, ec)) continue;
        const fs::path partial = to / (name + ".partial");
        fs::copy_file(entry.path(), partial, fs::copy_options::overwrite_existing, ec);
        if (!ec) fs::rename(partial, to / name, ec);
    }
}

fs::path PrimedRegions(const fs::path& cache, std::initializer_list<CharacterClass> classes) {
    for (const CharacterClass klass : classes) CopyRegionFiles(g_region_store, cache, klass);
    return cache;
}

void PutU16(std::vector<uint8_t>& bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8);
}

uint32_t ReadU32At(const std::vector<uint8_t>& bytes, size_t offset) {
    uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i) value |= uint32_t(bytes[offset + i]) << (8 * i);
    return value;
}

void PutU32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

void PutName(std::vector<uint8_t>& bytes, size_t offset, const char* name) {
    std::memset(bytes.data() + offset, 0, kCharNameBytes);
    std::memcpy(bytes.data() + offset, name, std::strlen(name));
}

size_t RecordOffset(int slot, int character) {
    return slot * kDataSlotStride + kCharacterOffset + character * kCharacterStride;
}

void SetCharacter(std::vector<uint8_t>& bytes, int slot, int character, const char* name, uint16_t hp, uint8_t level,
                  uint16_t skill_points) {
    const size_t base = RecordOffset(slot, character);
    PutU32(bytes, base, 0); // present marker (not the empty 0xCC fill)
    PutU16(bytes, base + kCharHpCurrent, hp);
    PutU16(bytes, base + kCharHpMax, hp);
    PutU16(bytes, base + kCharSkillPoints, skill_points);
    bytes[base + kCharLevel] = level;
    PutName(bytes, base + kCharName, name);
    PutName(bytes, base + kCharNameSecond, name);
}

std::vector<uint8_t> MakeSyntheticSave() {
    std::vector<uint8_t> bytes(kSaveFileSize, 0xCC);
    std::memcpy(bytes.data() + kSaveMagicOffset, "DCSD", 4);
    const uint32_t gold[] = {100, 7757, 100};
    for (size_t slot = 0; slot < kDataSlotCount; ++slot) {
        PutU32(bytes, slot * kDataSlotStride + kDataSlotGoldOffset, gold[slot]);
    }
    SetCharacter(bytes, 0, 0, "Eppie", 349, 14, 15);
    SetCharacter(bytes, 0, 1, "Allie", 300, 0, 1);
    PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
    return bytes;
}

void WriteBytes(const fs::path& path, const std::vector<uint8_t>& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

bool ReadBytes(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// A texel of a Fighter helmet sprite: with the helmet hidden it is repainted, cleared or kept as TestFighterBareHead checks.
bool InFighterHelmetSprite(CharacterClass klass, std::string_view key, int x, int y) {
    if (klass != CharacterClass::kFighter || key != "helmet") return false;
    const std::span<const HelmetSpriteRule> rules = FighterHelmetSprites();
    return std::any_of(rules.begin(), rules.end(), [&](const HelmetSpriteRule& rule) { return rule.rect.Contains(x, y); });
}

void TestCrc32() {
    const std::vector<uint8_t> save = MakeSyntheticSave();
    const uint32_t stored = [&] {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= static_cast<uint32_t>(save[i]) << (8 * i);
        }
        return v;
    }();
    CHECK(stored == SaveCrc32(save));
    CHECK(SaveCrc32(save) != SaveCrc32(std::vector<uint8_t>(save.begin() + 4, save.end())));

    const std::string check = std::string(4, '\0') + "123456789";
    CHECK(SaveCrc32(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(check.data()), check.size())) == 0xCBF43926u);
    const auto bitwise = [](std::span<const uint8_t> bytes) {
        uint32_t crc = 0xFFFFFFFFu;
        for (size_t i = 4; i < bytes.size(); ++i) {
            crc ^= bytes[i];
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        return crc ^ 0xFFFFFFFFu;
    };
    std::vector<uint8_t> pattern(4099);
    for (size_t i = 0; i < pattern.size(); ++i) pattern[i] = static_cast<uint8_t>(i * 131 + (i >> 5));
    for (size_t size = 0; size <= 40; ++size) CHECK(SaveCrc32(std::span<const uint8_t>(pattern.data(), size)) == bitwise({pattern.data(), size}));
    CHECK(SaveCrc32(pattern) == bitwise(pattern) && SaveCrc32(save) == bitwise(save));
}

void TestParseValid() {
    const std::vector<uint8_t> save = MakeSyntheticSave();
    const SaveModel model = SaveModel::FromBytes(save);
    CHECK(model.valid());
    CHECK(model.crc_valid());
    CHECK(model.errors().empty());
    CHECK(model.slots().size() == kDataSlotCount);
}

void TestInvalidCrc() {
    std::vector<uint8_t> save = MakeSyntheticSave();
    save[0] ^= 0xFF;
    const SaveModel model = SaveModel::FromBytes(save);
    CHECK(!model.valid());
    CHECK(!model.errors().empty());
}

void TestTruncated() {
    const std::vector<uint8_t> save = MakeSyntheticSave();
    const std::vector<uint8_t> truncated(save.begin(), save.begin() + 1024);
    std::vector<std::string> errors;
    CHECK(!ValidateSave(truncated, errors));
    CHECK(!errors.empty());
}

void TestSlots() {
    const SaveModel model = SaveModel::FromBytes(MakeSyntheticSave());
    CHECK(model.Slot(0) != nullptr);
    CHECK(model.Slot(2) != nullptr);
    CHECK(model.Slot(3) == nullptr);
    CHECK(model.slots()[0].gold == 100);
    CHECK(model.slots()[1].gold == 7757);
    CHECK(model.slots()[2].gold == 100);
}

void TestCharacters() {
    const SaveModel model = SaveModel::FromBytes(MakeSyntheticSave());
    const CharacterView* first = model.Character(0, 0);
    const CharacterView* second = model.Character(0, 1);
    const CharacterView* empty = model.Character(0, 5);
    CHECK(first && first->present);
    CHECK(second && second->present);
    CHECK(empty && !empty->present);
    CHECK(first->name == "Eppie");
    CHECK(second->name == "Allie");
    CHECK(first->hp_current == 349 && first->hp_max == 349);
    CHECK(first->skill_points == 15);
    CHECK(SaveModel::DisplayedLevel(first->level_stored) == 15);
    CHECK(SaveModel::DisplayedLevel(second->level_stored) == 1);
    // Character stride: the second record is exactly one stride past the first.
    CHECK(second->record_offset - first->record_offset == kCharacterStride);
}

void TestEdits() {
    SaveModel model = SaveModel::FromBytes(MakeSyntheticSave());
    CHECK(model.SetGold(0, 12345));
    CHECK(model.slots()[0].gold == 12345);
    CHECK(model.SetLevel(0, 0, 255));
    CHECK(model.Character(0, 0)->level_stored == 254);
    CHECK(model.SetSkillPoints(0, 0, 200));
    CHECK(model.Character(0, 0)->skill_points == 200);
    CHECK(model.SetHp(0, 0, 500, 600));
    CHECK(model.Character(0, 0)->hp_current == 500 && model.Character(0, 0)->hp_max == 600);
    CHECK(!model.SetHp(0, 0, 700, 600)); // current above max is refused
    CHECK(model.SetName(0, 0, "Bruno"));
    CHECK(model.Character(0, 0)->name == "Bruno");
    CHECK(!model.SetName(0, 0, "toolongname")); // over 8 characters is refused
    CHECK(!model.SetLevel(0, 0, 300));          // above the legal maximum is refused
    CHECK(!model.SetLevel(0, 5, 10));           // an empty character is refused
}

void TestSerializeRecomputesCrc() {
    SaveModel model = SaveModel::FromBytes(MakeSyntheticSave());
    model.SetGold(0, 9999);
    const std::vector<uint8_t> serialized = model.Serialize();
    const SaveModel reopened = SaveModel::FromBytes(serialized);
    CHECK(reopened.valid());
    CHECK(reopened.crc_valid());
    CHECK(reopened.slots()[0].gold == 9999);
}

void TestAtomicWrite(const fs::path& base) {
    const fs::path target = base / "atomic" / "SAVE0.DAT";
    const std::vector<uint8_t> save = MakeSyntheticSave();
    const auto error = WriteSaveAtomically(target, save, ValidateSave);
    CHECK(!error.has_value());
    std::vector<uint8_t> on_disk;
    CHECK(ReadBytes(target, on_disk));
    CHECK(on_disk == save);

    // A write that fails validation leaves the target untouched.
    std::vector<uint8_t> bad = save;
    bad[0] ^= 0xFF; // corrupt the CRC
    const auto bad_error = WriteSaveAtomically(target, bad, ValidateSave);
    CHECK(bad_error.has_value());
    std::vector<uint8_t> after_failure;
    CHECK(ReadBytes(target, after_failure));
    CHECK(after_failure == save);
}

void TestBackupRestore(const fs::path& base) {
    const fs::path save_dir = base / "savedata" / "1" / "CUSA10454" / "SAVEDATA00";
    const fs::path save0 = save_dir / "SAVE0.DAT";
    WriteBytes(save0, MakeSyntheticSave());
    const fs::path backup_folder = base / "save_backups";

    const auto backup = CreateBackup(backup_folder, save0, "CUSA10454", "SAVEDATA00");
    CHECK(backup.has_value());
    CHECK(fs::exists(backup->file));
    CHECK(fs::exists(backup->meta));

    // Never overwrites an old backup.
    const auto second = CreateBackup(backup_folder, save0, "CUSA10454", "SAVEDATA00");
    CHECK(second.has_value()); // a new timestamp, not the same file
    CHECK(second->file != backup->file);

    const std::vector<BackupInfo> backups = ListBackups(backup_folder);
    CHECK(backups.size() >= 2);

    // Restore the first backup over a changed save.
    SaveModel model = SaveModel::FromFile(save0);
    model.SetGold(0, 55555);
    WriteSaveAtomically(save0, model.Serialize(), ValidateSave);
    const auto restore_error = RestoreBackup(*backup, save0, backup_folder, "CUSA10454", "SAVEDATA00");
    CHECK(!restore_error.has_value());
    const SaveModel restored = SaveModel::FromFile(save0);
    CHECK(restored.valid());
    CHECK(restored.slots()[0].gold == 100);
}

void TestImport(const fs::path& base) {
    const std::vector<uint8_t> save = MakeSyntheticSave();
    const fs::path good_file = base / "import_good" / "SAVE0.DAT";
    WriteBytes(good_file, save);
    const ImportResult good = InspectImport(good_file);
    CHECK(good.valid);
    CHECK(good.data_slots == static_cast<int>(kDataSlotCount));
    CHECK(good.characters == 2);

    std::vector<uint8_t> bad = save;
    bad[0] ^= 0xFF;
    const fs::path bad_file = base / "import_bad" / "SAVE0.DAT";
    WriteBytes(bad_file, bad);
    const ImportResult rejected = InspectImport(bad_file);
    CHECK(!rejected.valid);
    CHECK(!rejected.errors.empty());

    // Title id recognition for the Apollo Vita/PS3 ids.
    CHECK(std::string(ImportPlatformOf("PCSE00019")) == "Vita");
    CHECK(std::string(ImportPlatformOf("BLUS30767")) == "PS3");
    CHECK(ImportRegionOf("PCSB00408") == "Europe");
    CHECK(std::string(ImportPlatformOf("NOTREAL")) == "");
}

SaveModel ModelWithColors(const std::vector<std::vector<int>>& rows) {
    std::vector<uint8_t> bytes = MakeSyntheticSave();
    for (size_t character = 0; character < rows.size(); ++character) {
        bytes[RecordOffset(0, int(character)) + kCharClass] = uint8_t(rows[character][0]);
        bytes[RecordOffset(0, int(character)) + kCharColor] = uint8_t(rows[character][1]);
    }
    PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
    return SaveModel::FromBytes(bytes);
}

fs::path WriteEditableSave(const fs::path& user, const std::vector<uint8_t>& bytes) {
    const fs::path file = user / "savedata" / "1" / "CUSA10454" / "SAVEDATA00" / "SAVE0.DAT";
    fs::remove_all(user);
    WriteBytes(file, bytes);
    return file;
}

SaveEdit OpenEdit(const fs::path& user) {
    std::vector<DiscoveredSave> saves = DiscoverSaves(user, "CUSA10454");
    CHECK(saves.size() == 1);
    return SaveEdit(saves.front(), BackupFolder(user));
}

void TestSaveEdit(const fs::path& base) {
    const fs::path user = base / "edit_user";
    const SaveModel model = ModelWithColors({{1, 2}, {4, 0}});
    const std::vector<uint8_t> original(model.bytes().begin(), model.bytes().end());
    const fs::path file = WriteEditableSave(user, original);

    SaveEdit edit = OpenEdit(user);
    CHECK(!edit.dirty());
    CHECK(edit.Apply() == SaveEdit::Result::kNothingToApply);
    std::vector<uint8_t> on_disk;
    CHECK(ReadBytes(file, on_disk) && on_disk == original);
    CHECK(ListBackups(BackupFolder(user)).empty());

    CHECK(edit.working().SetColor(0, 0, 4));
    CHECK(edit.dirty());
    CHECK(edit.working().Character(0, 0)->color == 4 && edit.persisted().Character(0, 0)->color == 2);
    edit.Discard();
    CHECK(!edit.dirty() && edit.working().Character(0, 0)->color == 2);
    CHECK(ReadBytes(file, on_disk) && on_disk == original);

    CHECK(edit.working().SetColor(0, 0, 4));
    CHECK(edit.working().SetColor(0, 0, 2));
    CHECK(!edit.dirty()); // back at the saved value

    CHECK(edit.working().SetColor(0, 0, 4));
    const std::vector<std::string> changes = DescribeColorChanges(edit.save(), edit.persisted(), edit.working());
    CHECK(changes.size() == 1 && changes[0] == "CUSA10454 DATA 1 slot 1 Amazon Eppie native colour 2 -> 4");
    CHECK(edit.Apply() == SaveEdit::Result::kApplied);
    CHECK(!edit.dirty());
    CHECK(edit.persisted().Character(0, 0)->color == 4 && edit.working().Character(0, 0)->color == 4);
    CHECK(ReadBytes(file, on_disk));
    CHECK(on_disk.size() == original.size() && SaveModel::FromBytes(on_disk).valid());
    size_t differing = 0;
    size_t differing_at = 0;
    for (size_t i = 4; i < on_disk.size(); ++i) {
        if (on_disk[i] != original[i]) {
            ++differing;
            differing_at = i;
        }
    }
    CHECK(differing == 1 && differing_at == RecordOffset(0, 0) + kCharColor && on_disk[differing_at] == 4);
    CHECK(ListBackups(BackupFolder(user)).size() == 1);
    CHECK(!fs::exists(fs::path(file.string() + ".tmp")));

    const SaveEdit reopened = OpenEdit(user);
    CHECK(!reopened.dirty() && reopened.persisted().Character(0, 0)->color == 4);
    CHECK(reopened.persisted().Character(0, 1)->color == 0 && reopened.persisted().Character(0, 1)->name == "Allie");
}

void TestInvalidAppearance(const fs::path& base) {
    const fs::path user = base / "invalid_user";
    const SaveModel corrupt = ModelWithColors({{1, 1}, {3, 9}});
    CHECK(corrupt.valid());
    CHECK(!corrupt.Character(0, 1)->color_valid() && corrupt.Character(0, 0)->color_valid());
    const std::vector<uint8_t> original(corrupt.bytes().begin(), corrupt.bytes().end());
    const fs::path file = WriteEditableSave(user, original);

    SaveEdit edit = OpenEdit(user);
    const std::optional<InvalidAppearance> invalid = edit.FirstInvalidAppearance();
    CHECK(invalid && invalid->slot == 0 && invalid->character == 1 && invalid->value == 9 && invalid->name == "Allie");
    CHECK(!edit.dirty());
    CHECK(!edit.working().SetColor(0, 1, 5) && !edit.working().SetColor(0, 1, -1));

    CHECK(edit.working().SetLevel(0, 0, 9));
    CHECK(edit.Apply() == SaveEdit::Result::kInvalidAppearance);
    std::vector<uint8_t> on_disk;
    CHECK(ReadBytes(file, on_disk) && on_disk == original);
    CHECK(ListBackups(BackupFolder(user)).empty());

    CHECK(edit.working().SetColor(0, 1, 3));
    CHECK(!edit.FirstInvalidAppearance());
    CHECK(edit.Apply() == SaveEdit::Result::kApplied);
    const SaveModel fixed = SaveModel::FromFile(file);
    CHECK(fixed.valid() && fixed.Character(0, 1)->color == 3 && fixed.Character(0, 0)->color == 1);
    CHECK(SaveModel::DisplayedLevel(fixed.Character(0, 0)->level_stored) == 9);
}

void TestNoChangeGuarantee() {
    const std::vector<uint8_t> save = MakeSyntheticSave();
    const SaveModel model = SaveModel::FromBytes(save);
    CHECK(model.valid());
    // Selecting and serializing without any edit must reproduce the input byte for byte.
    const std::vector<uint8_t> serialized = model.Serialize();
    CHECK(serialized == save);
}

void TestRealSave(const fs::path& source_dir) {
    // Copies a real save to a temporary location and checks the parser agrees with the verified layout.
    const fs::path real = source_dir / "user" / "test-client-b" / "savedata" / "1" / "CUSA10454" / "SAVEDATA00" / "SAVE0.DAT";
    std::error_code ec;
    if (!fs::is_regular_file(real, ec)) {
        std::printf("real save not present, skipping its check\n");
        return;
    }
    const fs::path copy = fs::temp_directory_path() / "dcp_save_editor_real" / "SAVE0.DAT";
    fs::remove_all(copy.parent_path(), ec);
    fs::create_directories(copy.parent_path(), ec);
    fs::copy_file(real, copy, ec);
    CHECK(!ec);

    const SaveModel model = SaveModel::FromFile(copy);
    CHECK(model.valid());
    CHECK(model.crc_valid());
    // The verified Pro layout has 3 DATA slots and gold in the first at the known offset.
    CHECK(model.slots().size() == kDataSlotCount);
    CHECK(model.slots()[0].gold <= kMaxGold);
    bool any_present = false;
    for (const CharacterView& character : model.slots()[0].characters) {
        any_present = any_present || character.present;
    }
    CHECK(any_present);
    fs::remove_all(copy.parent_path(), ec);
}

void TestDiscovery(const fs::path& base) {
    const fs::path save0 = base / "savedata" / "1" / "CUSA10454" / "SAVEDATA00" / "SAVE0.DAT";
    WriteBytes(save0, MakeSyntheticSave());
    const std::vector<DiscoveredSave> saves = DiscoverSaves(base, "CUSA10454");
    CHECK(saves.size() == 1);
    CHECK(saves[0].title_id == "CUSA10454");
    CHECK(saves[0].region == "USA");
    CHECK(saves[0].current);
    CHECK(saves[0].model.valid());
    CHECK(fs::exists(saves[0].save0_path));
}

void PutBit(std::vector<uint8_t>& out, size_t& bit, int value) {
    if (value) out[bit >> 3] |= uint8_t(1 << (bit & 7));
    ++bit;
}

void PutBits(std::vector<uint8_t>& out, size_t& bit, int value, int count) {
    for (int i = 0; i < count; ++i) PutBit(out, bit, (value >> i) & 1);
}

// Solid mode-6 block: endpoints carry a p-bit after the alpha bits, index 0 everywhere.
std::vector<uint8_t> MakeMode6Block(int r, int g, int b, int a, int pbit) {
    std::vector<uint8_t> block(16, 0);
    size_t bit = 0;
    for (int i = 0; i < 6; ++i) PutBit(block, bit, 0);
    PutBit(block, bit, 1);
    for (const int channel : {r, g, b, a}) {
        PutBits(block, bit, channel, 7);
        PutBits(block, bit, channel, 7);
    }
    PutBit(block, bit, pbit);
    PutBit(block, bit, pbit);
    for (int t = 0; t < 16; ++t) PutBits(block, bit, 0, t == 0 ? 3 : 4);
    return block;
}

void TestBc7Decode() {
    const std::vector<uint8_t> block = MakeMode6Block(64, 96, 32, 120, 1);
    uint8_t rgba[64];
    DecodeBc7Block(block.data(), rgba);
    for (int t = 0; t < 16; ++t) {
        CHECK(rgba[t * 4 + 0] == 129 && rgba[t * 4 + 1] == 193 && rgba[t * 4 + 2] == 65 && rgba[t * 4 + 3] == 241);
    }

    // Mode 1, partition 0 (texels 2,3,6,7,... in subset 1): endpoint bits run channel by channel across all four
    // endpoints, then one shared p-bit per subset.
    std::vector<uint8_t> two(16, 0);
    size_t bit = 0;
    PutBit(two, bit, 0);
    PutBit(two, bit, 1);
    PutBits(two, bit, 0, 6);
    for (const int value : {10, 10, 50, 50}) PutBits(two, bit, value, 6); // red: subset 0 e0 e1, subset 1 e0 e1
    for (const int value : {20, 20, 40, 40}) PutBits(two, bit, value, 6); // green
    for (const int value : {30, 30, 5, 5}) PutBits(two, bit, value, 6);   // blue
    PutBit(two, bit, 1); // subset 0 p-bit
    PutBit(two, bit, 0); // subset 1 p-bit
    DecodeBc7Block(two.data(), rgba);
    const auto expand7 = [](int v) { return (v << 1) | (v >> 6); };
    CHECK(rgba[0] == expand7(10 << 1 | 1) && rgba[1] == expand7(20 << 1 | 1) && rgba[2] == expand7(30 << 1 | 1));
    CHECK(rgba[2 * 4 + 0] == expand7(50 << 1) && rgba[2 * 4 + 1] == expand7(40 << 1) && rgba[2 * 4 + 2] == expand7(5 << 1));
    CHECK(rgba[3] == 255 && rgba[2 * 4 + 3] == 255);
}

std::vector<uint8_t> MakeSolidPack(int r, int g, int b, int a) {
    const size_t gnf = 0xC0;
    std::vector<uint8_t> pack(gnf + 0x100 + 16, 0);
    std::memcpy(pack.data(), "FTEX", 4);
    PutU32(pack, 0x08, 0x80);
    PutU32(pack, 0x0C, 1);
    std::memcpy(pack.data() + 0x80, "FTX0", 4);
    PutU32(pack, 0x88, uint32_t(gnf - 0x80));
    std::memcpy(pack.data() + gnf, "GNF ", 4);
    PutU32(pack, gnf + 16 + 4, 41u << 20);     // BC7
    PutU32(pack, gnf + 16 + 8, 3 | (3 << 14)); // 4x4
    const std::vector<uint8_t> block = MakeMode6Block(r, g, b, a, 0);
    std::memcpy(pack.data() + gnf + 0x100, block.data(), 16);
    return pack;
}

void TestFtxDecode() {
    const std::vector<uint8_t> pack = MakeSolidPack(64, 96, 32, 120);
    std::string error;
    const std::optional<FtxTexture> texture = DecodeFtx(pack, &error);
    CHECK(texture.has_value());
    if (!texture) return;
    CHECK(texture->width == 4 && texture->height == 4);
    CHECK(texture->rgba[0] == 128 && texture->rgba[1] == 192 && texture->rgba[2] == 64 && texture->rgba[3] == 240);
    CHECK(FtxSurfaceCount(pack) == 1);
    const std::optional<FtxSurface> surface = ReadFtxSurface(pack, 0, &error);
    CHECK(surface && surface->Texel(3, 3)[1] == 192 && surface->Texel(-5, 99)[0] == 128);
    CHECK(!ReadFtxSurface(pack, 1, &error).has_value());

    std::string rejected;
    CHECK(!DecodeFtx(std::vector<uint8_t>(16, 0), &rejected).has_value());
    CHECK(!rejected.empty());
}

void PutF32(std::vector<uint8_t>& bytes, size_t offset, float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    PutU32(bytes, offset, bits);
}

void PutQuad(std::vector<uint8_t>& bytes, size_t at, float left, float top, float right, float bottom) {
    const float corners[4][2] = {{left, top}, {left, bottom}, {right, bottom}, {right, top}};
    PutF32(bytes, at, (left + right) / 2);
    PutF32(bytes, at + 4, (top + bottom) / 2);
    for (int c = 0; c < 4; ++c) {
        PutF32(bytes, at + 8 + c * 8, corners[c][0]);
        PutF32(bytes, at + 12 + c * 8, corners[c][1]);
    }
    PutF32(bytes, at + 40, left);
    PutF32(bytes, at + 44, top);
}

// One animation, one track, one frame, one key, two layers: a full square (layer 0) and its left half (layer 1).
std::vector<uint8_t> MakeSyntheticMbs() {
    std::vector<uint8_t> mbs(0x400, 0);
    std::memcpy(mbs.data(), "FMBS", 4);
    mbs[0x14] = 0x72;
    const size_t colors = 0x120, sources = 0x138, destinations = 0x168, layers = 0x1C8, keys = 0x1E8, transforms = 0x204,
                 frames = 0x228, animations = 0x248, tracks = 0x278;
    PutU32(mbs, 0xB0, colors);       PutU16(mbs, 0x54, 1);
    PutU32(mbs, 0xB8, sources);      PutU16(mbs, 0x56, 1);
    PutU32(mbs, 0xC0, destinations); PutU16(mbs, 0x58, 2);
    PutU32(mbs, 0xD0, layers);       PutU32(mbs, 0x50, 2);
    PutU32(mbs, 0xE0, keys);         PutU16(mbs, 0x62, 1);
    PutU32(mbs, 0xE8, transforms);   PutU16(mbs, 0x5E, 1);
    PutU32(mbs, 0xF0, frames);       PutU16(mbs, 0x60, 1);
    PutU32(mbs, 0xF8, animations);   PutU16(mbs, 0x64, 1);
    PutU32(mbs, 0x100, tracks);      PutU16(mbs, 0x66, 1);
    std::memset(mbs.data() + colors, 0xFF, 0x18);
    PutQuad(mbs, sources, 0.0f, 0.0f, 1.0f, 1.0f);
    PutQuad(mbs, destinations, -10.0f, -20.0f, 10.0f, 0.0f);
    PutQuad(mbs, destinations + 0x30, -10.0f, -20.0f, 0.0f, 0.0f);
    for (int layer = 0; layer < 2; ++layer) {
        const size_t at = layers + size_t(layer) * 0x10;
        mbs[at + 5] = 1;
        PutU16(mbs, at + 14, uint16_t(layer)); // destination
    }
    PutF32(mbs, keys + 0, -10.0f); PutF32(mbs, keys + 4, -20.0f); PutF32(mbs, keys + 8, 10.0f); PutF32(mbs, keys + 12, 0.0f);
    PutU16(mbs, keys + 22, 2);
    PutF32(mbs, transforms + 24, 1.0f);
    PutF32(mbs, transforms + 28, 1.0f);
    PutU32(mbs, transforms + 32, 0xFFFFFFFF);
    PutU16(mbs, frames + 6, 1);
    PutF32(mbs, animations + 0, -10.0f); PutF32(mbs, animations + 4, -20.0f);
    PutF32(mbs, animations + 8, 10.0f); PutF32(mbs, animations + 12, 0.0f);
    std::memcpy(mbs.data() + animations + 0x10, "IDLE", 4);
    mbs[animations + 0x2A] = 1;
    PutU16(mbs, tracks + 2, 1);
    return mbs;
}

void TestMbsParse() {
    const std::vector<uint8_t> bytes = MakeSyntheticMbs();
    std::string error;
    const std::optional<Mbs> mbs = ParseMbs(bytes, &error);
    CHECK(mbs.has_value());
    if (!mbs) return;
    CHECK(mbs->animations.size() == 1 && mbs->animations[0].name == "IDLE");
    CHECK(mbs->layers.size() == 2 && mbs->keys[0].layer_count == 2);
    CHECK(FrameLayers(*mbs, 0, 0) == std::vector<uint32_t>({0, 1}));

    std::vector<uint8_t> bad = bytes;
    bad[0] = 'X';
    CHECK(!ParseMbs(bad).has_value());
    std::vector<uint8_t> dangling = bytes;
    PutU16(dangling, 0x1C8 + 14, 9); // a layer naming a destination quad that does not exist
    CHECK(!ParseMbs(dangling, &error).has_value());
    std::vector<uint8_t> truncated(bytes.begin(), bytes.begin() + 0x200);
    CHECK(!ParseMbs(truncated).has_value());
}

void TestSpriteRender() {
    const std::optional<Mbs> mbs = ParseMbs(MakeSyntheticMbs());
    const std::optional<FtxSurface> surface = ReadFtxSurface(MakeSolidPack(127, 0, 0, 127), 0);
    CHECK(mbs && surface);
    if (!mbs || !surface) return;
    SpriteRequest request;
    request.mbs = &*mbs;
    request.scale = 2.0f;
    request.textures[0] = &*surface;
    const SpriteImage image = RenderSprite(request);
    CHECK(image.width == 40 && image.height == 40);
    const auto at = [&](int x, int y) { return size_t(y) * size_t(image.width) + size_t(x); };
    CHECK(image.rgba[at(30, 20) * 4] == 254 && image.rgba[at(30, 20) * 4 + 3] == 254);
    CHECK(image.layer[at(30, 20)] == 0); // right half: only the square
    CHECK(image.layer[at(10, 20)] == 1); // left half: the second layer is drawn last

    request.visible = [](uint32_t layer) { return layer == 0; };
    CHECK(RenderSprite(request).layer[at(10, 20)] == 0);
    request.visible = nullptr;
    request.shade = [](uint32_t layer, uint8_t, int, int, std::array<uint8_t, 4>& texel) {
        if (layer == 1) texel = {0, 0, 254, 255};
    };
    const SpriteImage shaded = RenderSprite(request);
    CHECK(shaded.rgba[at(10, 20) * 4 + 2] == 254 && shaded.rgba[at(10, 20) * 4] == 0);
    CHECK(shaded.rgba[at(30, 20) * 4] == 254);
}

void TestNativeColor() {
    std::vector<uint8_t> bytes = MakeSyntheticSave();
    bytes[RecordOffset(0, 0) + kCharClass] = 1;
    bytes[RecordOffset(0, 0) + kCharColor] = 3;
    bytes[RecordOffset(0, 1) + kCharClass] = 4;
    PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
    SaveModel model = SaveModel::FromBytes(bytes);
    CHECK(model.valid());
    CHECK(model.Character(0, 0)->klass == CharacterClass::kAmazon && model.Character(0, 0)->color == 3);
    CHECK(model.Character(0, 1)->klass == CharacterClass::kSorceress);
    CHECK(ClassFromId(5) == CharacterClass::kWizard);
    CHECK(!model.SetColor(0, 0, kNativeColorCount));
    CHECK(!model.SetColor(0, 5, 1)); // empty record
    CHECK(model.SetColor(0, 0, 1));
    const std::vector<uint8_t> written = model.Serialize();
    CHECK(written[RecordOffset(0, 0) + kCharColor] == 1);
    CHECK(SaveModel::FromBytes(written).Character(0, 0)->color == 1);
    size_t changed = 0;
    for (size_t i = 4; i < written.size(); ++i) changed += written[i] != bytes[i];
    CHECK(changed == 1);

    CHECK(NativeColorMessage(CharacterClass::kFighter, 0) == 871);
    CHECK(NativeColorMessage(CharacterClass::kAmazon, 0) == 876);
    CHECK(NativeColorMessage(CharacterClass::kDwarf, 4) == 885);
    CHECK(NativeColorMessage(CharacterClass::kElf, 2) == 888);
    CHECK(NativeColorMessage(CharacterClass::kSorceress, 0) == 891);
    CHECK(NativeColorMessage(CharacterClass::kWizard, 4) == 900);
    CHECK(NativeColorMessage(CharacterClass::kWizard, 5) == -1);
    CHECK(NativeColorAtlas(CharacterClass::kAmazon, 0) == "PLAYER/AMAZON00.FTX");
    CHECK(NativeColorAtlas(CharacterClass::kSorceress, 3) == "PLAYER/SORCERESS03.FTX");
    CHECK(NativeColorAtlas(CharacterClass::kSorceress, 5).empty() && NativeColorAtlas(CharacterClass::kFighter, -1).empty());
    for (const CharacterClass klass : kCharacterClasses) {
        CHECK(std::string(ClassName(klass)).size() > 2);
    }
    CHECK(std::string(ClassName(ClassFromId(4))) == "Sorceress" && std::string(ClassName(ClassFromId(5))) == "Wizard");
    CHECK(std::string(ClassName(ClassFromId(0))) == "Fighter" && std::string(ClassName(ClassFromId(1))) == "Amazon");
    CHECK(std::string(ClassName(ClassFromId(2))) == "Elf" && std::string(ClassName(ClassFromId(3))) == "Dwarf");
}

uint64_t Fnv1a(const std::vector<uint8_t>& bytes) {
    uint64_t hash = 1469598103934665603ull;
    for (const uint8_t byte : bytes) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}

size_t Opaque(const SpriteImage& image) {
    size_t count = 0;
    for (size_t p = 3; p < image.rgba.size(); p += 4) count += image.rgba[p] >= 128;
    return count;
}

// The installed USA game, when the source tree has one: every class's portrait and all five presets come out of the
// real files.
void TestRealArt(const fs::path& source_dir) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    std::error_code ec;
    if (!fs::is_regular_file(app0 / "DRACRO.CPK", ec)) {
        std::printf("installed game not present, skipping the character art check\n");
        return;
    }
    CharacterArt art(ArtSourcesOf(app0, "DRACRO_US.CPK"));
    const char* const names[6][5] = {
        {"Sterling Silver", "Burnished Bronze", "Divine Gold", "True Steel", "Oxblood Copper"},
        {"Platinum Blonde", "Ash Blonde", "Honey Blonde", "Lilac Blonde", "Brunette"},
        {"Sunny Forest", "Rocky Brown", "Snow Aqua", "Maple Scarlet", "Grayish Grandeur"},
        {"Ivory White", "Crimson Red", "Ebony Dark", "Cedar Brown", "Amber Yellow"},
        {"Silky Black", "Deep Crow", "Crescent Night", "Dark Blue", "Wine Scarlet"},
        {"Black Sapphire", "Rhodolite Garnet", "Grayish Quartz", "Spinel Violet", "Blue Turquoise"},
    };
    int rendered = 0;
    for (const CharacterClass klass : kCharacterClasses) {
        const SpriteImage* face = art.Portrait(klass);
        CHECK(face != nullptr);
        if (face) {
            CHECK(face->width >= 90 && face->width <= 140 && face->height >= 90 && face->height <= 140);
            CHECK(Opaque(*face) > size_t(face->width * face->height) / 2);
        }
        std::set<uint64_t> hashes;
        for (int color = 0; color < kNativeColorCount; ++color) {
            CHECK(art.ColorName(klass, color, "US") == names[int(klass)][color]);
            const SpriteImage* figure = art.Preview(klass, color);
            CHECK(figure != nullptr);
            if (!figure) continue;
            ++rendered;
            CHECK(figure->width >= 300 && figure->width <= 700 && figure->height >= 380 && figure->height <= 700);
            CHECK(Opaque(*figure) > size_t(figure->width * figure->height) / 6);
            CHECK(figure->layer.size() == size_t(figure->width) * size_t(figure->height));
            hashes.insert(Fnv1a(figure->rgba));
        }
        CHECK(hashes.size() == size_t(kNativeColorCount)); // every preset is a different picture
        CHECK(art.Preview(klass, kNativeColorCount) == nullptr && art.Preview(klass, -1) == nullptr);
        CHECK(art.ColorName(klass, kNativeColorCount, "US").empty());
    }
    CHECK(rendered == 30);

    // Portuguese (Brazil) shows the translation's own colour names; English and the other slots are unchanged.
    CharacterArtSources translated_sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    for (const GameBuild& build : SupportedBuilds()) {
        if (!translated_sources.translation && build.translation->source.empty()) translated_sources.translation = build.translation;
    }
    CharacterArt translated(translated_sources);
    const char* const dwarf_portuguese[] = {"Branco Marfim", "Vermelho Carmesim", "Ébano Escuro", "Marrom Cedro", "Amarelo Âmbar"};
    for (int color = 0; color < kNativeColorCount; ++color) {
        CHECK(translated.ColorName(CharacterClass::kDwarf, color, "US", "pt-BR") == dwarf_portuguese[color]);
        CHECK(translated.ColorName(CharacterClass::kDwarf, color, "US") == names[int(CharacterClass::kDwarf)][color]);
        CHECK(translated.ColorName(CharacterClass::kDwarf, color, "FR", "pt-BR") == translated.ColorName(CharacterClass::kDwarf, color, "FR")); // another slot keeps its text
    }
    CHECK(translated.ColorName(CharacterClass::kDwarf, kNativeColorCount, "US", "pt-BR").empty());

    CHECK(art.ColorName(CharacterClass::kAmazon, 0, "FR") == "Blond platine");
    CHECK(art.ColorName(CharacterClass::kAmazon, 0, "ES") == "Rubio platino");
    CHECK(art.ColorName(CharacterClass::kWizard, 0, "FR") == "Saphir noir");
    CHECK(!art.ColorName(CharacterClass::kAmazon, 0, "").empty());

    const SpriteImage* platinum = art.Preview(CharacterClass::kAmazon, 0);
    const SpriteImage* brunette = art.Preview(CharacterClass::kAmazon, 4);
    CHECK(platinum && brunette);
    if (platinum && brunette) {
        CHECK(platinum->width == brunette->width && platinum->height == brunette->height);
        size_t same_layer = 0;
        for (size_t p = 0; p < platinum->layer.size(); ++p) same_layer += platinum->layer[p] == brunette->layer[p];
        CHECK(same_layer * 100 >= platinum->layer.size() * 98); // only edge alpha differs between painted atlases
        CHECK(Fnv1a(platinum->rgba) == 0xc7a2e5425ab369ebull);
        CHECK(Fnv1a(brunette->rgba) == 0x70f1ee801d1c6e14ull);
    }
}

#ifdef DCP_SOURCE_DIR
std::string ReadSource(const char* relative) {
    std::ifstream in(fs::path(DCP_SOURCE_DIR) / relative, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
#endif

std::vector<uint8_t> SaveWithDifficulties(int slot, std::initializer_list<int> values) {
    std::vector<uint8_t> bytes = MakeSyntheticSave();
    int character = 0;
    for (const int value : values) {
        if (character >= 2) SetCharacter(bytes, slot, character, "Cleo", 100, 5, 0);
        bytes[RecordOffset(slot, character) + kCharColor] = 0;
        bytes[RecordOffset(slot, character) + kCharDifficulty] = uint8_t(value);
        ++character;
    }
    PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
    return bytes;
}

void TestDifficultyModel() {
    const SaveModel model = SaveModel::FromBytes(SaveWithDifficulties(0, {4, 2, 0}));
    CHECK(model.Character(0, 0)->difficulty == 4 && model.Character(0, 1)->difficulty == 2 && model.Character(0, 2)->difficulty == 0);
    CHECK(kCharDifficulty == kCharacterStride + 0xA9);
    CHECK(model.Character(0, 0)->record_offset + kCharDifficulty == model.Character(0, 1)->record_offset + 0xA9);

    CHECK(DifficultyName(0) == "Normal" && DifficultyName(1) == "Hard" && DifficultyName(2) == "Hard");
    CHECK(DifficultyName(3) == "Infernal" && DifficultyName(4) == "Infernal" && DifficultyName(kDifficultyUltimate) == "Ultimate");
    CHECK(DifficultyName(5).empty() && DifficultyName(0xCC).empty());
    for (int raw = 0; raw < 256; ++raw) {
        const DcpDifficulty category = dcp_difficulty_of(raw);
        CHECK(DifficultyName(uint8_t(raw)) == (category == DCP_DIFFICULTY_UNKNOWN ? std::string_view() : std::string_view(dcp_difficulty_name(category))));
    }
    CHECK(IsEditableDifficulty(0) && IsEditableDifficulty(2) && IsEditableDifficulty(4) && IsEditableDifficulty(99));
    for (const int refused : {1, 3, 5, 98, 100, 0xCC, -1, 256}) CHECK(!IsEditableDifficulty(refused));

    SaveModel edited = model;
    for (const int refused : {1, 3, 5, 98, 100, -1}) CHECK(!edited.SetDifficulty(0, 0, refused));
    CHECK(!edited.SetDifficulty(0, 5, 2) && !edited.SetDifficulty(3, 0, 2) && !edited.SetDifficulty(0, 16, 2));
    CHECK(std::ranges::equal(edited.bytes(), model.bytes()));

    CHECK(edited.SetDifficulty(0, 1, 4));
    CHECK(edited.Character(0, 1)->difficulty == 4);
    CHECK(edited.Character(0, 0)->difficulty == 4 && edited.Character(0, 2)->difficulty == 0);
    size_t differing = 0;
    for (size_t i = 0; i < edited.bytes().size(); ++i) differing += edited.bytes()[i] != model.bytes()[i];
    CHECK(differing == 1 && edited.bytes()[RecordOffset(0, 1) + kCharDifficulty] == 4);

    const SaveModel unknown = SaveModel::FromBytes(SaveWithDifficulties(0, {0xCC, 99, 7}));
    CHECK(unknown.Character(0, 0)->difficulty == 0xCC && DifficultyName(unknown.Character(0, 0)->difficulty).empty());
    CHECK(unknown.Character(0, 1)->difficulty == 99 && DifficultyName(unknown.Character(0, 1)->difficulty) == "Ultimate");
    CHECK(unknown.Character(0, 2)->difficulty == 7);

    const std::vector<uint8_t> save = SaveWithDifficulties(0, {4, 2});
    CHECK(SaveModel::FromBytes(save).Serialize() == save);
    const std::vector<uint8_t> truncated(save.begin(), save.begin() + 4096);
    SaveModel broken = SaveModel::FromBytes(truncated);
    CHECK(!broken.valid() && !broken.SetDifficulty(0, 0, 2));
}

void TestDifficultyUltimate(const fs::path& base) {
    CHECK(kEditableDifficulties.size() == 4 && kEditableDifficulties[3] == 0x63 && kDifficultyUltimate == 0x63);
    for (const auto& [value, expected] : {std::pair{0, uint8_t(0)}, {2, uint8_t(2)}, {4, uint8_t(4)}, {99, uint8_t(0x63)}}) {
        SaveModel model = SaveModel::FromBytes(SaveWithDifficulties(0, {1, 3, 0xCC}));
        CHECK(model.SetDifficulty(0, 0, value));
        CHECK(model.Serialize()[RecordOffset(0, 0) + kCharDifficulty] == expected);
    }

    const std::vector<uint8_t> original = SaveWithDifficulties(0, {0, 2, 4, 1});
    for (const int from : {0, 2, 4}) {
        std::vector<uint8_t> bytes = original;
        bytes[RecordOffset(0, 0) + kCharDifficulty] = uint8_t(from);
        PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
        SaveModel model = SaveModel::FromBytes(bytes);
        CHECK(model.SetDifficulty(0, 0, 99) && model.Character(0, 0)->difficulty == 99);
        const SaveModel reread = SaveModel::FromBytes(model.Serialize());
        CHECK(reread.valid() && reread.crc_valid() && reread.Character(0, 0)->difficulty == 99);
        CHECK(reread.Character(0, 1)->difficulty == 2 && reread.Character(0, 2)->difficulty == 4 && reread.Character(0, 3)->difficulty == 1);
    }

    const fs::path user = base / "difficulty_ultimate_user";
    const fs::path file = WriteEditableSave(user, original);
    std::vector<uint8_t> on_disk;
    SaveEdit edit = OpenEdit(user);
    CHECK(edit.working().SetDifficulty(0, 0, 99) && edit.dirty());
    edit.Discard();
    CHECK(!edit.dirty() && ReadBytes(file, on_disk) && on_disk == original && ListBackups(BackupFolder(user)).empty());

    CHECK(edit.working().SetDifficulty(0, 0, 99));
    CHECK(edit.Apply() == SaveEdit::Result::kApplied);
    CHECK(ReadBytes(file, on_disk));
    size_t differing = 0;
    for (size_t i = 4; i < on_disk.size(); ++i) differing += on_disk[i] != original[i];
    CHECK(differing == 1 && on_disk[RecordOffset(0, 0) + kCharDifficulty] == 0x63);
    const SaveModel reloaded = SaveModel::FromBytes(on_disk);
    CHECK(reloaded.valid() && reloaded.crc_valid() && reloaded.Character(0, 0)->difficulty == 99);
    CHECK(reloaded.Character(0, 3)->difficulty == 1 && reloaded.Character(1, 0) && !reloaded.Character(1, 0)->present);
    CHECK(ListBackups(BackupFolder(user)).size() == 1);

    CHECK(edit.working().SetDifficulty(0, 0, 0) && edit.Apply() == SaveEdit::Result::kApplied);
    CHECK(SaveModel::FromFile(file).Character(0, 0)->difficulty == 0);
    CHECK(!ListBackups(BackupFolder(user)).empty());
}

void TestDifficultySlots() {
    std::vector<uint8_t> bytes = SaveWithDifficulties(0, {4, 2});
    SetCharacter(bytes, 1, 0, "Slotb", 100, 5, 0);
    bytes[RecordOffset(1, 0) + kCharDifficulty] = 0;
    PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
    SaveModel model = SaveModel::FromBytes(bytes);
    CHECK(model.Character(0, 0)->difficulty == 4 && model.Character(1, 0)->difficulty == 0);
    CHECK(model.SetDifficulty(1, 0, 2));
    CHECK(model.Character(1, 0)->difficulty == 2 && model.Character(0, 0)->difficulty == 4 && model.Character(0, 1)->difficulty == 2);
}

void TestDifficultyEdit(const fs::path& base) {
    const fs::path user = base / "difficulty_user";
    const std::vector<uint8_t> original = SaveWithDifficulties(0, {4, 2, 0xCC});
    const fs::path file = WriteEditableSave(user, original);
    std::vector<uint8_t> on_disk;

    SaveEdit edit = OpenEdit(user);
    CHECK(!edit.dirty() && edit.Apply() == SaveEdit::Result::kNothingToApply);
    CHECK(edit.working().SetDifficulty(0, 0, 0));
    CHECK(edit.dirty() && edit.persisted().Character(0, 0)->difficulty == 4 && edit.working().Character(0, 1)->difficulty == 2);
    edit.Discard();
    CHECK(!edit.dirty() && edit.working().Character(0, 0)->difficulty == 4);
    CHECK(ReadBytes(file, on_disk) && on_disk == original && ListBackups(BackupFolder(user)).empty());

    CHECK(edit.working().SetDifficulty(0, 0, 2) && edit.working().SetDifficulty(0, 0, 4));
    CHECK(!edit.dirty());

    CHECK(edit.working().SetDifficulty(0, 1, 4));
    CHECK(edit.Apply() == SaveEdit::Result::kApplied && !edit.dirty());
    CHECK(ReadBytes(file, on_disk) && on_disk.size() == original.size());
    size_t differing = 0;
    for (size_t i = 4; i < on_disk.size(); ++i) differing += on_disk[i] != original[i];
    CHECK(differing == 1 && on_disk[RecordOffset(0, 1) + kCharDifficulty] == 4);
    const SaveModel reloaded = SaveModel::FromBytes(on_disk);
    CHECK(reloaded.valid() && reloaded.crc_valid());
    CHECK(reloaded.Character(0, 0)->difficulty == 4 && reloaded.Character(0, 1)->difficulty == 4);
    CHECK(reloaded.Character(0, 2)->difficulty == 0xCC);
    CHECK(ListBackups(BackupFolder(user)).size() == 1 && !fs::exists(fs::path(file.string() + ".tmp")));

    CHECK(edit.working().SetDifficulty(0, 0, 0));
    std::vector<uint8_t> changed_elsewhere = on_disk;
    changed_elsewhere[RecordOffset(0, 0) + kCharLevel] ^= 1;
    PutU32(changed_elsewhere, kSaveCrcOffset, SaveCrc32(changed_elsewhere));
    WriteBytes(file, changed_elsewhere);
    CHECK(edit.Apply() == SaveEdit::Result::kStale);
    CHECK(ReadBytes(file, on_disk) && on_disk == changed_elsewhere && ListBackups(BackupFolder(user)).size() == 1);

    const fs::path unknown_user = base / "difficulty_unknown_user";
    const fs::path unknown_file = WriteEditableSave(unknown_user, SaveWithDifficulties(0, {0xCC, 99}));
    SaveEdit other = OpenEdit(unknown_user);
    CHECK(other.working().SetLevel(0, 0, 30));
    CHECK(other.Apply() == SaveEdit::Result::kApplied);
    const SaveModel kept = SaveModel::FromFile(unknown_file);
    CHECK(kept.Character(0, 0)->difficulty == 0xCC && kept.Character(0, 1)->difficulty == 99);
}

void TestDifficultyRealSave(const fs::path& source_dir) {
    const fs::path real = source_dir / "user" / "savedata" / "1" / "CUSA10454" / "SAVEDATA00" / "SAVE0.DAT";
    std::ifstream in(real, std::ios::binary);
    if (!in) return;
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const SaveModel model = SaveModel::FromBytes(bytes);
    if (!model.valid() || model.Character(0, 0)->name != "George") return;
    CHECK(model.Character(0, 0)->klass == CharacterClass::kDwarf);
    for (const CharacterView& character : model.slots()[0].characters) {
        if (character.present) CHECK(!DifficultyName(character.difficulty).empty());
    }
}

void TestDifficultyPage() {
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t editor = page.find("void EditorPage::DrawCharacterEditor(");
    const size_t difficulty = page.find("void EditorPage::DrawDifficulty(");
    const size_t next = page.find("void EditorPage::DrawCharacter(");
    CHECK(editor != std::string::npos && difficulty != std::string::npos && editor < difficulty && difficulty < next);
    const std::string editor_body = page.substr(editor, difficulty - editor);
    const size_t name_row = editor_body.find("(ui, \"Name\", true");
    const size_t difficulty_row = editor_body.find("DrawDifficulty(");
    const size_t level_row = editor_body.find("(ui, \"Level\", false");
    CHECK(name_row != std::string::npos && name_row < difficulty_row && difficulty_row < level_row);
    CHECK(editor_body.find("DrawDifficulty(", difficulty_row + 1) == std::string::npos);
    const size_t data_select = page.find("##select_slot");
    CHECK(data_select != std::string::npos && (data_select < editor || data_select > next));
    const std::string body = page.substr(difficulty, next - difficulty);
    CHECK(body.find("BeginCombo(\"##difficulty\"") != std::string::npos && body.find("SetDifficulty(") != std::string::npos);
    CHECK(body.find("Apply") == std::string::npos);
    const std::string portuguese = ReadSource("launcher/localization/pt_br_ui_text.cpp");
    for (const char* key : {"\nDifficulty\tDificuldade\n", "Difficulty belongs to this character and can be changed here\tA dificuldade pertence a este personagem e pode ser alterada aqui\n",
                            "\nNormal\tNormal\n", "\nHard\tDif\xC3\xAD" "cil\n", "\nInfernal\tInfernal\n", "\nUltimate\tSupremo\n"}) {
        CHECK(portuguese.find(key) != std::string::npos);
    }
#endif
}

const GameBuild* FindBuild(std::string_view label) {
    for (const GameBuild& build : SupportedBuilds()) {
        if (label == build.label) return &build;
    }
    return nullptr;
}

void MakeBuildFolder(const GameRoots& roots, const GameBuild& build) {
    fs::create_directories(roots.prepared / build.folder);
}

void WriteSaveFor(const fs::path& user, const char* title, const char* folder, const std::vector<uint8_t>& bytes) {
    WriteBytes(user / "savedata" / "1" / title / folder / "SAVE0.DAT", bytes);
}

void TestEditorModel(const fs::path& base) {
    const fs::path root = base / "model";
    fs::remove_all(root);
    const GameRoots roots{root / "game" / "prepared", root / "game" / "image"};
    const GameBuild* us100 = FindBuild("CUSA10454 1.00 USA");
    const GameBuild* us101 = FindBuild("CUSA10454 1.01 USA");
    const GameBuild* jp100 = FindBuild("CUSA07001 1.00 Japan");
    const GameBuild* asia = FindBuild("CUSA10209 1.00 Asia/Hong Kong");
    CHECK(us100 && us101 && jp100 && asia);
    if (!us100 || !us101 || !jp100 || !asia) return;
    for (const GameBuild* build : {us100, us101, jp100}) MakeBuildFolder(roots, *build);

    const std::vector<EditorBuild> builds = ListEditorBuilds(roots, us101);
    CHECK(builds.size() == 3);
    CHECK(builds.size() == 3 && builds[0].build == us100 && builds[1].build == us101 && builds[2].build == jp100);
    CHECK(builds.size() == 3 && !builds[0].configured && builds[1].configured && !builds[2].configured);
    CHECK(DefaultBuildIndex(builds) == 1);
    CHECK(DefaultBuildIndex(ListEditorBuilds(roots, nullptr)) == 0);
    CHECK(DefaultBuildIndex(ListEditorBuilds(roots, asia)) == 0); // the configured build is not installed
    CHECK(ListEditorBuilds(GameRoots{root / "nowhere", root / "nowhere"}, us100).empty());

    // US 1.00 and 1.01 are separate choices over the same savedata; the Japanese title has its own.
    const fs::path user = root / "user";
    const std::vector<uint8_t> save = MakeSyntheticSave();
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", save);
    WriteSaveFor(user, "CUSA10454", "SAVEDATA01", save);
    WriteSaveFor(user, "CUSA07001", "SAVEDATA00", save);
    std::vector<uint8_t> broken = save;
    broken[0] ^= 0xFF;
    WriteSaveFor(user, "CUSA10209", "SAVEDATA00", broken);
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user, "CUSA10454");
    CHECK(saves.size() == 4);
    const std::vector<size_t> for_us100 = SavesOfBuild(saves, builds[0]);
    const std::vector<size_t> for_us101 = SavesOfBuild(saves, builds[1]);
    const std::vector<size_t> for_jp = SavesOfBuild(saves, builds[2]);
    CHECK(for_us100.size() == 2 && for_us100 == for_us101);
    CHECK(for_jp.size() == 1);
    for (const size_t index : for_us100) CHECK(saves[index].title_id == "CUSA10454");
    for (const size_t index : for_jp) CHECK(saves[index].title_id == "CUSA07001");
    CHECK(for_us100.size() == 2 && saves[for_us100[0]].dir_name == "SAVEDATA00" && saves[for_us100[1]].dir_name == "SAVEDATA01");

    // Build description.
    GameCheck check;
    check.state = GameFileState::kValid;
    check.eboot_sha256 = "f9bff150c4c28507096e7e143a07492063ed89bf05ac6cb995a55a0946e3508a";
    const BuildInfo us = DescribeBuild(builds[0], roots, &check);
    CHECK(us.label == "CUSA10454 1.00 USA" && us.title_id == "CUSA10454" && us.version == "1.00" && us.region == "USA");
    CHECK(us.prepared == "game/prepared/v1.03");
    CHECK(us.archive == "DRACRO_US.CPK");
    CHECK(us.executable == "f9bff150c4c2...");
    CHECK(us.state == GameFileState::kValid);
    check.eboot_sha256 = "0123456789abcdef0123456789abcdef";
    CHECK(DescribeBuild(builds[0], roots, &check).executable == "0123456789ab...");
    CHECK(DescribeBuild(builds[0], roots, nullptr).executable == "f9bff150c4c2..." &&
          DescribeBuild(builds[0], roots, nullptr).state == GameFileState::kMissing);
    CHECK(DescribeBuild(builds[2], roots, nullptr).archive == "DRACRO.CPK");
    CHECK(DescribeBuild(builds[2], roots, nullptr).prepared == "game/prepared/CUSA07001-1.00");
    CHECK(ShortFingerprint("abc") == "abc" && ShortFingerprint("") == "");

    // Save description and choice labels.
    const DiscoveredSave& first = saves[for_us100[0]];
    const SaveInfo info = DescribeSaveFile(first);
    CHECK(info.title_id == "CUSA10454" && info.region == "USA" && info.characters == 2);
    CHECK(info.size == kSaveFileSize && info.crc == "Valid");
    CHECK(info.path.size() > 9 && info.path.substr(info.path.size() - 9) == "SAVE0.DAT");
    CHECK(info.modified.size() == 16 && info.modified[4] == '-' && info.modified[13] == ':');
    // The installed game line names the build as the Play page does: title id, version, region.
    const std::string label_us = builds[0].build->label, label_jp = builds[2].build->label;
    CHECK(label_us == "CUSA10454 1.00 USA" && label_jp == "CUSA07001 1.00 Japan");
    const std::string line = InstalledGameLine("Installed game", label_us, 1, "save found", "saves found");
    CHECK(line == "Installed game: CUSA10454 1.00 USA \xC2\xB7 1 save found");
    CHECK(InstalledGameLine("Installed game", label_us, 2, "save found", "saves found") ==
          "Installed game: CUSA10454 1.00 USA \xC2\xB7 2 saves found");
    CHECK(InstalledGameLine("Jogo instalado", label_jp, 2, "save encontrado", "saves encontrados") ==
          "Jogo instalado: CUSA07001 1.00 Japan \xC2\xB7 2 saves encontrados");
    // The separator is one real middle dot (U+00B7 as UTF-8), never its Latin-1 reading.
    CHECK(line.find("\xC3\x82") == std::string::npos && line.find(" \xC2\xB7 ") != std::string::npos);
    for (const std::string& text : {ReadSource("launcher/editor_model.cpp"), ReadSource("launcher/editor_page.cpp")}) {
        CHECK(text.find("\xC3\x82") == std::string::npos);
    }
    const DiscoveredSave* corrupt = nullptr;
    for (const DiscoveredSave& candidate : saves) {
        if (candidate.title_id == "CUSA10209") corrupt = &candidate;
    }
    CHECK(corrupt != nullptr);
    if (corrupt) {
        CHECK(DescribeSaveFile(*corrupt).crc != "Valid" && !DescribeSaveFile(*corrupt).crc.empty());
        CHECK(!corrupt->model.valid());
        CHECK(DescribeSaveFile(*corrupt).region == "Asia/Hong Kong");
    }

    // DATA 1..3 are records inside the file; SAVEDATA00 is the folder.
    CHECK(DataSlotName(0) == "DATA 1" && DataSlotName(1) == "DATA 2" && DataSlotName(2) == "DATA 3");
    CHECK(first.dir_name == "SAVEDATA00" && first.dir_name != DataSlotName(0));
    for (int slot = 0; slot < int(kDataSlotCount); ++slot) CHECK(first.dir_name.find(DataSlotName(slot)) == std::string::npos);
    const DataSlotInfo one = DescribeDataSlot(first.model, 0);
    CHECK(one.name == "DATA 1" && one.gold == 100 && one.characters == 2 && one.primary == "Eppie (Fighter)");
    const DataSlotInfo two = DescribeDataSlot(first.model, 1);
    CHECK(two.name == "DATA 2" && two.gold == 7757 && two.characters == 0 && two.primary.empty());
    CHECK(DescribeDataSlot(first.model, 3).characters == 0);
    CHECK(FirstPopulatedSlot(first.model) == 0 && FirstPopulatedSlot(SaveModel{}) == 0);
    // The Save Data combo lists every DATA slot of the one save: "DATA N - X characters".
    CHECK(DataSlotChoiceLabel(first.model, 0, "character", "characters") == "DATA 1 - 2 characters");
    CHECK(DataSlotChoiceLabel(first.model, 1, "character", "characters") == "DATA 2 - 0 characters");
    CHECK(DataSlotChoiceLabel(first.model, 2, "personagem", "personagens") == "DATA 3 - 0 personagens");
    CHECK(DataSlotChoiceLabel(SaveModel{}, 0, "character", "characters") == "DATA 1 - 0 characters");
}

std::string FunctionBody(const std::string& page, const std::string& signature);

size_t Count(const std::string& text, const std::string& needle) {
    size_t count = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) ++count;
    return count;
}

void TestEditorLayoutAudit() {
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    CHECK(!page.empty());
    // Every Begin has its End, so no child, style, font, id or disabled scope is left open.
    const std::pair<const char*, const char*> pairs[] = {
        {"ImGui::BeginChild(", "ImGui::EndChild()"},       {"ImGui::BeginCombo(", "ImGui::EndCombo()"},
        {"ImGui::BeginDisabled(", "ImGui::EndDisabled()"}, {"ImGui::BeginGroup(", "ImGui::EndGroup()"},
        {"ImGui::BeginTable(", "ImGui::EndTable()"},       {"ImGui::PushID(", "ImGui::PopID()"},
        {"ImGui::PushStyleVar(", "ImGui::PopStyleVar()"},
        {"ImGui::PushFont(", "ImGui::PopFont()"},          {"ImGui::PushClipRect(", "ImGui::PopClipRect()"},
    };
    for (const auto& [begin, end] : pairs) CHECK(Count(page, begin) == Count(page, end));
    CHECK(Count(page, "ImGui::PushStyleColor(") == Count(page, "ImGui::PopStyleColor()") + 3 * Count(page, "ImGui::PopStyleColor(3)"));
    CHECK(Count(page, "ImGui::BeginChild(") == 1 && Count(page, "ImGui::EndChild()") == 1);
    CHECK(page.find("BeginChild(\"##editor_body\"") != std::string::npos);
    CHECK(page.find("BeginTable(\"##appearance\"") != std::string::npos);
    for (const char* text : {"not a customization file", "no parts that can be edited separately"}) {
        CHECK(page.find(text) == std::string::npos);
        CHECK(ReadSource("launcher/appearance_custom.cpp").find(text) == std::string::npos);
    }
    // The native colours are only the Base Color choices; there is no Custom row or preset list.
    CHECK(page.find("is_custom") == std::string::npos && page.find("const int preset = row - 1;") == std::string::npos);
    // Moving the cursor past the last item without submitting another is what Dear ImGui rejects.
    CHECK(page.find("SetCursorPos") == std::string::npos && page.find("SetCursorScreenPos") == std::string::npos);
    CHECK(page.find("SetCursorPosX") == std::string::npos && page.find("SetCursorPosY") == std::string::npos);
    // The tabs are the only section switch, and the scrolling body is a child under them.
    CHECK(page.find("Segmented(\"##editor_section\"") == std::string::npos);
    CHECK(page.find("DrawChanges(ui);") < page.find("BeginChild(\"##editor_body\""));
#endif
}

void TestEditorSections() {
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const std::string header = ReadSource("launcher/editor_page.h");
    CHECK(!page.empty() && !header.empty());
    CHECK(page.find("{Tr(\"Character\"), Tr(\"Save Data\")}") == std::string::npos);
    CHECK(page.find("Tr(\"Save Data\"), Tr(\"Appearance\")") == std::string::npos && header.find("Section") == std::string::npos);
    CHECK(page.find("art_->Portrait(") != std::string::npos && page.find("Tr(\"Asset unavailable\")") != std::string::npos);
    // The green Editor status card is gone; the launcher's own page title and blurb head the page.
    CHECK(page.find("StatusCard") == std::string::npos && page.find("Tr(\"Editing\")") == std::string::npos);
    CHECK(page.find("Tr(\"Progression\")") == std::string::npos && page.find("Tr(\"Equipment\")") == std::string::npos);
    CHECK(Count(page, "Segmented(\"##editor_section\"") == 0 && Count(page, "Tr(\"Save Data\")") == 1 && Count(page, "Tr(\"Character\")") == 0);
    // The Editor opens on the saves of the installed game: Save Data row, game line, then loading or the characters.
    const std::string flow = FunctionBody(page, "void EditorPage::DrawCharacter(");
    const size_t choice = flow.find("DrawSaveData(ui);");
    const size_t line = flow.find("InstalledGameLine(");
    const size_t list = flow.find("DrawCharacterList(ui);");
    CHECK(choice != std::string::npos && choice < line && line < list);
    CHECK(flow.find("SelectedBuild()->build->label") != std::string::npos && flow.find("FriendlyBuildText") == std::string::npos);
    for (const char* gone : {"DrawBuild", "DrawSave(", "DrawDataSlot", "DrawTransfer", "Tr(\"Game Build\")", "select_build",
                             "SelectBuild", "Tr(\"Save path\")", "Tr(\"Savedata folder\")",
                             "Tr(\"Modified\")", "InfoGrid", "SaveChoiceLabel", "BuildChoiceLabel", "Save 1", "select_save", "SelectSave", "save_loader",
                             "Loading characters", "Headgear", "HeadgearRow"}) {
        CHECK(page.find(gone) == std::string::npos);
    }
    CHECK(header.find("DrawSave(") == std::string::npos && header.find("DrawBuild") == std::string::npos);
    for (const char* dead : {"DrawPortraitPlaceholder", "ClassAccent(character.klass)[0]", "Custom Colors", "Custom Color",
                             "Skin", "Primary clothing", "Secondary clothing", "Armor", "Accessories",
                             "AppearanceStore", "PresetStore", "AppearancePart"}) {
        CHECK(page.find(dead) == std::string::npos);
        CHECK(header.find(dead) == std::string::npos);
    }
    // One compact row of pending-changes controls, drawn above the section tabs.
    const size_t warning = page.find("Tr(row.status)");
    const size_t apply = page.find("Tr(\"Apply Changes\")");
    const size_t discard = page.find("Tr(\"Discard Changes\")");
    CHECK(warning != std::string::npos && apply != std::string::npos && discard != std::string::npos);
    CHECK(page.find("DrawChanges(ui);") < page.find("DrawCharacter(ui);"));
    // Only Apply Changes writes the save; the launcher's own Save never does.
    CHECK(page.find("ApplyAll(") != std::string::npos && page.find("edit_->Apply()") == std::string::npos);
    // Pending gameplay differences warn under the Apply row; an Apply updates the in-memory integrity and the pages.
    const std::string draw = FunctionBody(page, "void EditorPage::Draw(");
    CHECK(draw.find("Applying these changes will make this character ineligible for future competitive Leaderboard results.") !=
              std::string::npos && draw.find("kEditedCharacterPlayHelp") != std::string::npos);
    CHECK(draw.find("scope != kSharedScope") != std::string::npos &&
          draw.find("Applying these changes will make the shared Gold Held balance ineligible.") != std::string::npos);
    CHECK(page.find("Last eligible level") == std::string::npos);
    const std::string apply_changes = FunctionBody(page, "void EditorPage::ApplyChanges(");
    const auto notify = apply_changes.find("if (on_applied_) on_applied_();");
    CHECK(notify != std::string::npos && apply_changes.find("ReloadIntegrity();") < notify);
    const std::string launcher = ReadSource("launcher/launcher.cpp");
    CHECK(launcher.find("Save keeps the launcher settings. Play saves them and starts the game.") != std::string::npos);
    CHECK(launcher.find("editor_page_->dirty()") != std::string::npos);

    const std::string portuguese = ReadSource("launcher/localization/pt_br_ui_text.cpp");
    for (const char* dead : {"Custom Colors\t", "Primary clothing\t",
                             "Native Color\t", "Current preset\t"}) {
        CHECK(portuguese.find(dead) == std::string::npos);
    }
    for (const char* text : {"Part Color\t", "Edit Appearance\t", "Unable to load appearance\t", "Invalid appearance value\t",
                             "Asset unavailable\t", "\nColor\tCor\n", "Loading appearance...\tCarregando apar\xC3\xAAncia...\n"}) {
        CHECK(portuguese.find(text) != std::string::npos);
    }
    for (const char* dead : {"\nCurrent Color\t", "\nSaved Color\t", "\nChoose Custom to edit"}) {
        CHECK(portuguese.find(dead) == std::string::npos);
    }
#endif
}

void TestActionRow() {
    const ActionRow clean = ActionRowFor(false);
    const ActionRow dirty = ActionRowFor(true);
    CHECK(!clean.apply_enabled && !clean.apply_accent && !clean.discard_enabled && std::string(clean.status).empty());
    CHECK(dirty.apply_enabled && dirty.apply_accent && dirty.discard_enabled && std::string(dirty.status) == "Unsaved changes");
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t start = page.find("void EditorPage::DrawChanges(");
    const size_t end = page.find("\n}\n", start);
    const std::string row = page.substr(start, end - start);
    // Drawn every frame in the same order; only enabled state, accent and the right-hand text follow the changes.
    CHECK(row.find("return;") == std::string::npos);
    CHECK(row.find("Tr(\"Apply Changes\")") < row.find("Tr(\"Discard Changes\")"));
    CHECK(row.find("Tr(\"Discard Changes\")") < row.find("Tr(row.status)"));
    CHECK(row.find("BeginDisabled(!row.apply_enabled)") != std::string::npos);
    CHECK(row.find("BeginDisabled(!row.discard_enabled)") != std::string::npos);
    CHECK(page.find("    DrawChanges(ui);") < page.find("DrawCharacter(ui);"));
#endif
}

void TestSaveDataText() {
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    CHECK(page.find("Installed Build") == std::string::npos && page.find("Installed build") == std::string::npos);
    CHECK(Count(page, "Tr(\"Game Build\")") == 0);
    CHECK(page.find("Tr(\"Compatible with PS4, PS3 and PS Vita saves.\")") == std::string::npos);
    const std::string portuguese = ReadSource("launcher/localization/pt_br_ui_text.cpp");
    for (const std::string& text : {page, portuguese, ReadSource("launcher/save_import.cpp"), ReadSource("launcher/save_import.h")}) {
        std::string lower = text;
        for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
        CHECK(lower.find("apollo") == std::string::npos);
    }
    {
        std::string readme = ReadSource("README.md");
        for (char& c : readme) c = char(std::tolower(static_cast<unsigned char>(c)));
        size_t mentions = 0, credited = 0;
        for (size_t at = readme.find("apollo"); at != std::string::npos; at = readme.find("apollo", at + 1)) ++mentions;
        for (size_t at = readme.find("- ps3 save reading"); at != std::string::npos; at = readme.find("- ps3 save reading", at + 1)) {
            const size_t end = readme.find('\n', at);
            const std::string line = readme.substr(at, end - at);
            credited += line.find("apollo") != std::string::npos && line.find("none of their code") != std::string::npos;
        }
        CHECK(credited == 1 && mentions <= 2);
    }
    CHECK(portuguese.find("Compatible with PS4, PS3 and PS Vita saves.\t") != std::string::npos);
#endif
}

void TestCustomStore(const fs::path& base) {
    const fs::path path = base / "custom" / "character_customization.dat";
    fs::remove_all(path.parent_path());
    CustomStore store(path);
    CHECK(store.Load() && store.entries().empty());
    const CustomKey vivian{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon};
    const CustomKey other_slot{"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kAmazon};
    const CustomKey other_title{"CUSA07001", "SAVEDATA00", 0, 0, CharacterClass::kAmazon};
    CHECK(!(vivian == other_slot) && !(vivian == other_title));
    CHECK(vivian.Text() == "CUSA10454|SAVEDATA00|0|0|1");

    CustomLook look{true, 3, {}};
    look.Edit("hair").color = Rgb{10, 20, 30};
    look.Edit("tattoo").hidden = true;
    look.Edit("unused"); // no change: dropped
    store.Set(vivian, look);
    CHECK(store.Get(vivian) && store.Get(vivian)->parts.size() == 2);
    CHECK(!store.Get(other_slot) && !store.Get(other_title));
    CHECK(store.Save());

    CustomStore reloaded(path);
    CHECK(reloaded.Load() && reloaded == store);
    const std::optional<CustomLook> got = reloaded.Get(vivian);
    CHECK(got && got->enabled && got->base == 3);
    CHECK((got && got->Find("hair") && got->Find("hair")->color == (Rgb{10, 20, 30}) && !got->Find("hair")->hidden));
    CHECK(got && got->Find("tattoo") && got->Find("tattoo")->hidden && !got->Find("tattoo")->color);

    // Changing a value and putting it back is no change.
    CustomStore working = reloaded;
    CustomLook edited = *working.Get(vivian);
    edited.Edit("hair").color = Rgb{99, 99, 99};
    working.Set(vivian, edited);
    CHECK(!(working == reloaded));
    edited.Edit("hair").color = Rgb{10, 20, 30};
    working.Set(vivian, edited);
    CHECK(working == reloaded);

    // Reset Custom: no parts and not enabled removes the entry; no entry is the native look.
    CustomLook cleared{false, 3, {}};
    working.Set(vivian, cleared);
    CHECK(!working.Get(vivian) && working.entries().empty());

    // A newer or foreign file is refused and never overwritten.
    std::vector<uint8_t> bytes = store.Serialize();
    bytes[4] = 9;
    CustomStore newer(path);
    CHECK(!newer.Parse(bytes) && !newer.error().empty());
    CHECK(!newer.Save());
    std::vector<uint8_t> truncated = store.Serialize();
    truncated.resize(truncated.size() - 2);
    CHECK(!CustomStore(path).Parse(truncated));
}

std::vector<uint8_t> SaveWithCharacters(const std::vector<std::vector<int>>& rows, bool identities);

// ---- Appearance store regression (editor-appearance-store): a store this build cannot fully read never takes the
// Appearance controls away, never loses the looks it can read, and is never replaced before a copy of it is kept.

std::vector<uint8_t> SummerStore() {
    return fixture::SummerStoreV3().bytes;
}

std::string HexOffset(size_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "0x%zx", value);
    return text;
}

std::vector<uint8_t> FileBytes(const fs::path& path) {
    std::vector<uint8_t> bytes;
    return ReadBytes(path, bytes) ? bytes : std::vector<uint8_t>{};
}

// A store of the given version holding raw records: each is the key text, enabled, base, then its parts.
struct RawRecord {
    std::string key;
    uint8_t base = 0;
    std::vector<std::pair<std::string, uint8_t>> parts; // key, flags (colour 10,20,30)
};
std::vector<uint8_t> RawStore(uint32_t version, const std::vector<RawRecord>& records, uint32_t declared = UINT32_MAX) {
    std::vector<uint8_t> out = {'D', 'C', 'C', 'A'};
    const auto put32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i))); };
    const auto text = [&](const std::string& t) { out.push_back(uint8_t(t.size())); out.insert(out.end(), t.begin(), t.end()); };
    put32(version);
    put32(declared == UINT32_MAX ? uint32_t(records.size()) : declared);
    for (const RawRecord& record : records) {
        text(record.key);
        out.push_back(1);
        out.push_back(record.base);
        out.push_back(uint8_t(record.parts.size()));
        for (const auto& [key, flags] : record.parts) {
            text(key);
            out.insert(out.end(), {flags, 10, 20, 30});
        }
        if (version == kCustomStoreCostumeVersion) {
            text("");
            out.push_back(0);
        }
    }
    return out;
}

fs::path FreshStoreUser(const fs::path& base, const char* name) {
    const fs::path user = base / "appearance_store" / name;
    fs::remove_all(user);
    fs::create_directories(user);
    return user;
}

bool Contains(const std::vector<std::string>& lines, std::string_view text) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(text) != std::string::npos; });
}

// A version 3 store as the Summer Collection launchers write it (synthetic, the shape of the one reported), read whole and
// written back byte for byte.
void TestSummerStoreReads() {
    const fixture::SyntheticStore synthetic = fixture::SummerStoreV3();
    const std::vector<uint8_t>& bytes = synthetic.bytes;
    CHECK(synthetic.records.size() == 7 && bytes.size() > synthetic.records.back());
    CustomStore store(fs::path("unused"));
    CHECK(store.Parse(bytes)); // was: "customization file version 3 is not supported", every look and control lost
    const CustomStoreReport& report = store.report();
    CHECK(report.state == CustomStoreState::kRead && report.version == 3 && report.declared == 7 && report.loaded == 7);
    CHECK(report.skipped == 0 && report.lost == 0 && report.problems.empty() && store.error().empty() && store.Writable());
    CHECK(store.entries().size() == 7);
    const CustomKey elf{"CUSA10454", "SAVEDATA00", 1, 3, CharacterClass::kElf};
    const CustomKey fighter{"CUSA10454", "SAVEDATA00", 0, 6, CharacterClass::kFighter};
    const CustomKey sorceress_jp{"CUSA07001", "SAVEDATA00", 1, 2, CharacterClass::kSorceress};
    const std::optional<CustomLook> hood = store.Get(elf);
    CHECK(hood && hood->enabled && hood->base == 2 && hood->Find("hood") && hood->Find("hood")->hidden && !hood->KeepsCostume());
    const std::optional<CustomLook> armour = store.Get(fighter);
    CHECK(armour && armour->base == 1 && armour->parts.size() == 4 && armour->Find("crest_accent") &&
          armour->Find("crest_accent")->color == (Rgb{0x21, 0x84, 0xc6}) && !armour->Find("crest_accent")->hidden);
    CHECK(armour && armour->Find("helmet") && armour->Find("helmet")->hidden && !armour->Find("helmet")->color);
    CHECK(armour && armour->Find("horns") && armour->Find("horns")->hidden);
    CHECK(armour && armour->Find("shield_accent") && armour->Find("shield_accent")->color == (Rgb{0xe0, 0x7a, 0x10}));
    const std::optional<CustomLook> hair = store.Get(sorceress_jp);
    CHECK(hair && hair->base == 3 && hair->Find("hair") && hair->Find("hair")->color == (Rgb{0x3c, 0x50, 0xd8}));
    size_t summer = 0;
    for (const auto& [key, look] : store.entries()) {
        if (look.costume == "summer") {
            ++summer;
            CHECK(key.title_id == "CUSA10209" && look.enabled && look.parts.empty());
        }
    }
    CHECK(summer == 4);
    for (const auto& [klass, slot, base] : {std::tuple{CharacterClass::kSorceress, 7, 0}, {CharacterClass::kFighter, 8, 4},
                                            {CharacterClass::kAmazon, 9, 1}, {CharacterClass::kElf, 10, 2}}) {
        const std::optional<CustomLook> look = store.Get(CustomKey{"CUSA10209", "SAVEDATA00", 0, slot, klass});
        CHECK(look && look->costume == "summer" && look->base == base);
    }
    // The colours one costume keeps while it is worn: read and kept as they are.
    const std::optional<CustomLook> kept = store.Get(CustomKey{"CUSA10209", "SAVEDATA00", 0, 8, CharacterClass::kFighter});
    CHECK(kept && kept->wardrobe.size() == 1 && kept->wardrobe[0].costume == "summer" && kept->wardrobe[0].variant == 1);
    CHECK(kept && kept->wardrobe.size() == 1 && kept->wardrobe[0].parts.size() == 1 && kept->wardrobe[0].parts[0].key == "top" &&
          kept->wardrobe[0].parts[0].color == (Rgb{0x5a, 0xa0, 0x3c}));
    CHECK(store.Serialize() == bytes); // nothing of the costumes is lost on the way back
    const std::vector<std::string> log = store.DescribeLoad();
    CHECK(Contains(log, "store read") && Contains(log, "version 3") && Contains(log, "7 loaded") && Contains(log, "4 look(s) keep a costume"));
}

// The Appearance controls follow the character and the art alone; the store only decides whether Apply can write.
void TestAppearanceAvailability() {
    using enum CustomStoreState;
    for (const CharacterClass klass : kCharacterClasses) {
        const bool parts = !CustomPartsOf(klass).empty();
        CHECK(parts);
        for (const CustomStoreState state : {kMissing, kRead, kRecovered, kUnreadable, kNoAccess, kSetAside}) {
            const AppearanceAvailability available = AppearanceAvailabilityOf(true, true, parts, state);
            CHECK(available.controls); // the regression: a store error left Base Color alone
            CHECK(available.saves == (state != kUnreadable && state != kNoAccess));
            const std::string line = DescribeAvailability(klass, available, state);
            CHECK(line.find("controls shown") != std::string::npos && line.find(CustomStoreStateName(state)) != std::string::npos);
        }
        CHECK(!AppearanceAvailabilityOf(false, true, parts, kRead).controls); // an invalid colour value has no art to edit
        CHECK(!AppearanceAvailabilityOf(true, false, parts, kRead).controls); // the game's art could not be read
    }
    CHECK(AppearanceAvailabilityOf(true, true, true, kRecovered).notice == LooksNotice::kRecovered);
    CHECK(AppearanceAvailabilityOf(true, true, true, kUnreadable).notice == LooksNotice::kUnreadable);
    CHECK(AppearanceAvailabilityOf(true, true, true, kSetAside).notice == LooksNotice::kSetAside);
    CHECK(AppearanceAvailabilityOf(true, true, true, kNoAccess).notice == LooksNotice::kNoAccess);
    CHECK(AppearanceAvailabilityOf(true, true, true, kRead).notice == LooksNotice::kNone);
    CHECK(AppearanceAvailabilityOf(true, true, true, kMissing).notice == LooksNotice::kNone);
}

void TestStoreMissingEmptyAndValid(const fs::path& base) {
    // No file: nothing customised yet, every save allowed.
    const fs::path user = FreshStoreUser(base, "missing");
    CustomStore missing(CustomStorePath(user));
    CHECK(missing.Load() && missing.report().state == CustomStoreState::kMissing && missing.Writable() && missing.entries().empty());
    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kDwarf};
    CustomLook look = EditableLook(missing.Get(key), 2);
    CHECK(look.enabled && look.base == 2 && look.OverrideCount() == 0);
    look.SetPartColor("beard", Rgb{1, 2, 3});
    missing.Set(key, StorableLook(look));
    CHECK(missing.Save() && FileBytes(CustomStorePath(user)).size() > 12);
    CustomStore reread(CustomStorePath(user));
    CHECK(reread.Load() && reread == missing && reread.report().version == kCustomStoreVersion); // no costume: version 2

    // An empty file holds no look: read as recovered, saved over without a copy (there is nothing to keep).
    const fs::path empty_user = FreshStoreUser(base, "empty");
    WriteBytes(CustomStorePath(empty_user), {});
    CustomStore empty(CustomStorePath(empty_user));
    CHECK(!empty.Load() && empty.report().state == CustomStoreState::kRecovered && empty.Writable() && empty.entries().empty());
    CHECK(Contains(empty.report().problems, "the file is empty"));
    empty.Set(key, StorableLook(look));
    CHECK(empty.Save() && empty.report().state == CustomStoreState::kRead && empty.report().copy.empty());
    CustomStore empty_reread(CustomStorePath(empty_user));
    CHECK(empty_reread.Load() && empty_reread.Get(key) == StorableLook(look));

    // A valid version 2 store: read whole, written back byte for byte.
    const std::vector<uint8_t> v2 = FileBytes(CustomStorePath(user));
    CustomStore valid(fs::path("unused"));
    CHECK(valid.Parse(v2) && valid.Serialize() == v2 && valid.report().state == CustomStoreState::kRead);
}

void TestStoreUnreadable(const fs::path& base) {
    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kWizard};
    const std::vector<uint8_t> summer = SummerStore();
    std::vector<uint8_t> newer = summer;
    newer[4] = 9; // a version no launcher of ours wrote
    std::vector<uint8_t> foreign = summer;
    foreign[0] = 'X';
    const std::vector<uint8_t> cut_header(summer.begin(), summer.begin() + 7);
    for (const auto& [name, bytes, reason] : {std::tuple{"newer", newer, "store version 9 is not one this launcher reads"},
                                              std::tuple{"foreign", foreign, "not an appearance store"},
                                              std::tuple{"cut-header", cut_header, "the header is cut short"}}) {
        const fs::path user = FreshStoreUser(base, name);
        const fs::path path = CustomStorePath(user);
        WriteBytes(path, bytes);
        CustomStore saved(path);
        CHECK(!saved.Load() && saved.report().state == CustomStoreState::kUnreadable && !saved.Writable());
        CHECK(saved.entries().empty() && Contains(saved.report().problems, reason) && Contains(saved.DescribeLoad(), reason));
        // Editing goes on: the look starts from the character's native colour and all its controls are offered.
        const AppearanceAvailability available = AppearanceAvailabilityOf(true, true, true, saved.report().state);
        CHECK(available.controls && !available.saves && available.notice == LooksNotice::kUnreadable);
        CustomStore working = saved;
        CustomLook look = EditableLook(working.Get(key), 1);
        look.SetPartColor("robe", Rgb{9, 9, 9});
        working.Set(key, StorableLook(look));
        // Apply Changes refuses to replace what it could not read and says so; the file is untouched.
        ApplyOutcome refused = ApplyAll(nullptr, working, saved);
        CHECK(!refused.ok() && refused.custom_failed && !refused.custom_written && FileBytes(path) == bytes);
        CHECK(!working.error().empty() && !(working == saved)); // still pending, never reported saved

        // The copy cannot be made (its place is taken): nothing changes.
        const fs::path copy = CustomStoreCopyPath(path, bytes);
        fs::create_directories(copy);
        CustomStore blocked = saved;
        CHECK(!blocked.SetAside() && blocked.report().state == CustomStoreState::kUnreadable && !blocked.error().empty());
        CHECK(FileBytes(path) == bytes);
        fs::remove_all(copy);

        // Keep a Copy and Start New: the original is kept byte for byte, then Apply writes the new store.
        CHECK(saved.SetAside() && saved.report().state == CustomStoreState::kSetAside && saved.report().copy == copy);
        CHECK(FileBytes(copy) == bytes && FileBytes(path) == bytes);
        CHECK(saved.SetAside() && FileBytes(copy) == bytes); // a second time reuses the same copy
        working.AdoptFileState(saved);
        CHECK(working.Writable() && working.Get(key)); // the pending edit survived
        const ApplyOutcome applied = ApplyAll(nullptr, working, saved);
        CHECK(applied.ok() && applied.custom_written && saved == working && saved.report().state == CustomStoreState::kRead);
        CHECK(FileBytes(copy) == bytes);
        CustomStore restarted(path);
        CHECK(restarted.Load() && restarted.Get(key) && restarted.Get(key)->Find("robe")->color == (Rgb{9, 9, 9}));
        // Later Applies write normally.
        CustomStore next = saved;
        look.SetPartHidden("hood", true);
        next.Set(key, StorableLook(look));
        CHECK(ApplyAll(nullptr, next, saved).ok());
        CHECK(restarted.Load() && restarted.Get(key)->Find("hood") && restarted.Get(key)->Find("hood")->hidden);
    }
}

void TestStoreRecovery(const fs::path& base) {
    // Cut inside the last record: the six records before it are kept and one is reported unreachable.
    std::vector<uint8_t> truncated = SummerStore();
    truncated.resize(truncated.size() - 3);
    CustomStore cut(fs::path("unused"));
    CHECK(!cut.Parse(truncated) && cut.report().state == CustomStoreState::kRecovered && cut.Writable());
    CHECK(cut.entries().size() == 6 && cut.report().loaded == 6 && cut.report().lost == 1 && cut.report().declared == 7);
    const std::vector<size_t> records = fixture::SummerStoreV3().records;
    CHECK(Contains(cut.report().problems, "record 7 at offset " + HexOffset(records[6]) + ": cut short"));
    // Bytes past the declared records: every record is kept and the extra bytes are reported.
    std::vector<uint8_t> trailing = SummerStore();
    trailing.insert(trailing.end(), {1, 2, 3, 4, 5});
    CustomStore extra(fs::path("unused"));
    CHECK(!extra.Parse(trailing) && extra.report().state == CustomStoreState::kRecovered && extra.entries().size() == 7);
    CHECK(Contains(extra.report().problems, "5 byte(s) after the last record at offset " + HexOffset(SummerStore().size())));

    // Invalid records between valid ones are left out one by one; the others are read.
    const std::vector<uint8_t> mixed = RawStore(kCustomStoreVersion, {
        {"CUSA10454|SAVEDATA00|0|0|1", 0, {{"hair", 1}}},
        {"CUSA10454|SAVEDATA00|0|1|1", 9, {{"hair", 1}}},         // base colour out of range
        {"CUSA10454|SAVEDATA00|0|2|7", 0, {{"hair", 1}}},         // no class 7
        {"CUSA10454|SAVEDATA00|5|0|1", 0, {{"hair", 1}}},         // no DATA slot 5
        {"CUSA10454|SAVEDATA00|0|3x|1", 0, {{"hair", 1}}},        // not a number
        {"CUSA10454|SAVEDATA00|0|0", 0, {{"hair", 1}}},           // four fields
        {"CUSA10454|SAVEDATA00|0|0|1", 2, {{"tattoo", 2}}},       // the same character again
        {"CUSA07001|SAVEDATA00|1|4|3", 4, {{"beard", 1}, {"headgear", 2}}}, // an old key: dropped, the record kept
    });
    CustomStore partial(fs::path("unused"));
    CHECK(!partial.Parse(mixed) && partial.report().state == CustomStoreState::kRecovered);
    CHECK(partial.entries().size() == 2 && partial.report().skipped == 6 && partial.report().lost == 0);
    const std::optional<CustomLook> amazon = partial.Get({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon});
    CHECK(amazon && amazon->Find("hair") && !amazon->Find("tattoo")); // the first record wins over its duplicate
    const std::optional<CustomLook> dwarf = partial.Get({"CUSA07001", "SAVEDATA00", 1, 4, CharacterClass::kDwarf});
    CHECK(dwarf && dwarf->parts.size() == 1 && dwarf->Find("beard") && !dwarf->Find("headgear"));
    for (const char* reason : {"base color 9 is not 0 to 4", "class '7' is not 0 to 5", "DATA slot '5' is not 0 to 2",
                               "character slot '3x' is not 0 to 15", "has 4 fields, not 5", "the same character as an earlier record"}) {
        CHECK(Contains(partial.report().problems, reason));
    }
    CHECK(Contains(partial.DescribeLoad(), "store recovered") && Contains(partial.DescribeLoad(), "6 left out"));
    // A file of garbage that parses as records lists the first problems and counts the rest.
    std::vector<RawRecord> junk(100, RawRecord{"x", 0, {}});
    CustomStore noisy(fs::path("unused"));
    CHECK(!noisy.Parse(RawStore(kCustomStoreVersion, junk)) && noisy.report().skipped == 100 && noisy.report().problems.size() == 33);
    // A count larger than the records: the ones there are kept.
    CustomStore overcounted(fs::path("unused"));
    CHECK(!overcounted.Parse(RawStore(kCustomStoreVersion, {{"CUSA10454|SAVEDATA00|0|0|1", 0, {{"hair", 1}}}}, 50)));
    CHECK(overcounted.entries().size() == 1 && overcounted.report().lost == 49);

    // Saving a recovered store keeps a copy of the original first, then writes the readable looks with the edit.
    const fs::path user = FreshStoreUser(base, "recovered");
    const fs::path path = CustomStorePath(user);
    WriteBytes(path, truncated);
    CustomStore saved(path);
    CHECK(!saved.Load() && saved.report().Recovered() && saved.entries().size() == 6);
    const CustomKey key{"CUSA10454", "SAVEDATA00", 1, 2, CharacterClass::kSorceress};
    CustomStore working = saved;
    CustomLook look = EditableLook(working.Get(key), 3);
    look.SetPartColor("hair", Rgb{250, 0, 0});
    working.Set(key, StorableLook(look));
    // The copy cannot be made: nothing is written.
    const fs::path copy = CustomStoreCopyPath(path, truncated);
    fs::create_directories(copy);
    CHECK(!ApplyAll(nullptr, working, saved).ok() && FileBytes(path) == truncated && working.error().find("copy") != std::string::npos);
    fs::remove_all(copy);
    // Another launcher wrote the file since it was read: not replaced.
    WriteBytes(path, SummerStore());
    CHECK(!ApplyAll(nullptr, working, saved).ok() && FileBytes(path) == SummerStore() && !fs::exists(copy));
    WriteBytes(path, truncated);
    const ApplyOutcome applied = ApplyAll(nullptr, working, saved);
    CHECK(applied.ok() && applied.custom_written && FileBytes(copy) == truncated);
    CHECK(saved.report().state == CustomStoreState::kRead && saved.report().copy == copy);
    CustomStore restarted(path);
    CHECK(restarted.Load() && restarted.entries().size() == 7 && restarted.Get(key) == StorableLook(look));
    for (const auto& [kept, kept_look] : cut.entries()) CHECK(restarted.Get(kept) == kept_look);
    CHECK(restarted.report().version == kCustomStoreCostumeVersion); // the costumes it read are written back
    // A second Apply on the same Editor: written like any other, no new copy.
    CustomStore again = saved;
    look.SetPartHidden("hat", true);
    again.Set(key, StorableLook(look));
    CHECK(ApplyAll(nullptr, again, saved).ok() && restarted.Load() && restarted.Get(key)->Find("hat")->hidden);
    size_t copies = 0;
    for (const auto& entry : fs::directory_iterator(user)) copies += entry.path().filename().string().find(".kept-") != std::string::npos;
    CHECK(copies == 1);
}

void TestStoreAccessFailures(const fs::path& base) {
    // The store cannot be read (here: a folder in its place). Editing goes on; Apply says it could not save the looks.
    const fs::path user = FreshStoreUser(base, "no_access");
    const fs::path path = CustomStorePath(user);
    fs::create_directories(path);
    CustomStore saved(path);
    CHECK(!saved.Load() && saved.report().state == CustomStoreState::kNoAccess && !saved.Writable() && !saved.SetAside());
    const AppearanceAvailability available = AppearanceAvailabilityOf(true, true, true, saved.report().state);
    CHECK(available.controls && !available.saves && available.notice == LooksNotice::kNoAccess);
    CustomStore working = saved;
    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kElf};
    CustomLook look = EditableLook(std::nullopt, 0);
    look.SetPartColor("hood", Rgb{4, 5, 6});
    working.Set(key, StorableLook(look));
    const ApplyOutcome blocked = ApplyAll(nullptr, working, saved);
    CHECK(!blocked.ok() && blocked.custom_failed && !blocked.custom_written && fs::is_directory(path) && !(working == saved));

    // The store cannot be written (its temporary file's place is taken): the original stays, nothing reports saved.
    const fs::path write_user = FreshStoreUser(base, "no_write");
    const fs::path store_path = CustomStorePath(write_user);
    WriteBytes(store_path, SummerStore());
    CustomStore readable(store_path);
    CHECK(readable.Load());
    CustomStore edited = readable;
    edited.Set(key, StorableLook(look));
    fs::create_directories(fs::path(store_path.string() + ".tmp") / "occupied");
    const ApplyOutcome outcome = ApplyAll(nullptr, edited, readable);
    CHECK(!outcome.ok() && outcome.custom_failed && FileBytes(store_path) == SummerStore() && !(edited == readable));
    CHECK(edited.error().find("could not write") != std::string::npos);
    fs::remove_all(fs::path(store_path.string() + ".tmp"));
    CHECK(ApplyAll(nullptr, edited, readable).ok() && readable == edited);
}

// Every Appearance action of every class keeps the costume another launcher put on, and Apply / Discard / reopen behave.
void TestStoreEditorActions(const fs::path& base) {
    const fs::path user = FreshStoreUser(base, "actions");
    const fs::path path = CustomStorePath(user);
    WriteBytes(path, SummerStore());
    CustomStore saved(path);
    CHECK(saved.Load());
    std::mt19937 random(7);
    for (const CharacterClass klass : kCharacterClasses) {
        const std::span<const CustomPart> parts = CustomPartsOf(klass);
        CHECK(!parts.empty());
        const CustomKey key{"CUSA10209", "SAVEDATA00", 1, int(klass), klass};
        const std::optional<CustomLook> summer = CustomLook{true, 1, {}, "summer", {CostumeColors{"summer", 2, {PartLook{"top", Rgb{1, 1, 1}, false}}}}};
        CustomStore working = saved;
        working.Set(key, *summer);
        CHECK(saved.Get(key) == std::nullopt && working.Get(key) == summer);
        // Base Color, Part Color, Random, Hidden, Reset Part, All Colors Random, Reset Custom on every part.
        CustomLook look = EditableLook(working.Get(key), 1);
        CHECK(look.costume == "summer" && look.wardrobe == summer->wardrobe);
        look.base = 4;
        for (const CustomPart& part : parts) {
            look.SetPartColor(part.key, NextRandomColor(random, std::nullopt));
            look.SetPartHidden(part.key, true);
        }
        CHECK(look.OverrideCount() == parts.size());
        look.ResetPart(parts.front().key);
        CHECK(look.OverrideCount() == parts.size() - 1 && !look.Find(parts.front().key));
        look.RandomizeColors(klass, random);
        CHECK(look.OverrideCount() == parts.size() && look.Find(parts.back().key)->hidden);
        working.Set(key, StorableLook(look));
        CHECK(working.Get(key)->costume == "summer" && working.Get(key)->base == 4);
        look.ResetOverrides();
        working.Set(key, StorableLook(look));
        const std::optional<CustomLook> reset = working.Get(key);
        CHECK(reset && reset->OverrideCount() == 0 && reset->costume == "summer" && reset->wardrobe == summer->wardrobe);
        // A disabled stored look keeps its costume when edited.
        CustomLook disabled = *summer;
        disabled.enabled = false;
        CHECK(EditableLook(disabled, 0).costume == "summer" && EditableLook(disabled, 0).enabled);
        // Apply, then a reopened Editor and a restarted launcher find the look and every other one.
        look.SetPartColor(parts.back().key, Rgb{33, 66, 99});
        working.Set(key, StorableLook(look));
        CHECK(ApplyAll(nullptr, working, saved).ok() && saved == working);
        CustomStore reopened(path);
        CHECK(reopened.Load() && reopened == saved && reopened.report().version == kCustomStoreCostumeVersion);
        CHECK(reopened.Get(key)->Find(parts.back().key)->color == (Rgb{33, 66, 99}) && reopened.Get(key)->costume == "summer");
        // Discard: the working copy goes back to the saved one and nothing is written.
        const std::vector<uint8_t> before = FileBytes(path);
        CustomStore discarded = saved;
        look.SetPartColor(parts.back().key, Rgb{0, 0, 0});
        discarded.Set(key, StorableLook(look));
        CHECK(!(discarded == saved));
        discarded = saved;
        CHECK(discarded == saved && FileBytes(path) == before);
    }
    // The seven looks of the reported file are all still there, untouched.
    CustomStore original(fs::path("unused"));
    CHECK(original.Parse(SummerStore()));
    CustomStore final_store(path);
    CHECK(final_store.Load() && final_store.entries().size() == 7 + kCharacterClasses.size());
    for (const auto& [key, look] : original.entries()) CHECK(final_store.Get(key) == look);
    // Slots, DATA slots, builds and classes are separate characters.
    const CustomKey base_key{"CUSA10454", "SAVEDATA00", 0, 6, CharacterClass::kFighter};
    CHECK(final_store.Get(base_key).has_value());
    for (const CustomKey& other : {CustomKey{"CUSA10454", "SAVEDATA00", 0, 5, CharacterClass::kFighter},
                                   CustomKey{"CUSA10454", "SAVEDATA00", 1, 6, CharacterClass::kFighter},
                                   CustomKey{"CUSA10209", "SAVEDATA00", 0, 6, CharacterClass::kFighter},
                                   CustomKey{"CUSA10454", "SAVEDATA01", 0, 6, CharacterClass::kFighter},
                                   CustomKey{"CUSA10454", "SAVEDATA00", 0, 6, CharacterClass::kAmazon}}) {
        CHECK(!final_store.Get(other));
    }
}

// A failed Apply puts the store back byte for byte, even a version 3 file with costumes.
void TestStoreRollback(const fs::path& base) {
    const fs::path user = FreshStoreUser(base, "rollback");
    const SaveModel model = ModelWithColors({{1, 0}, {4, 2}});
    const fs::path save = WriteEditableSave(user, std::vector<uint8_t>(model.bytes().begin(), model.bytes().end()));
    WriteBytes(CustomStorePath(user), SummerStore());
    CustomStore saved(CustomStorePath(user));
    CHECK(saved.Load());
    SaveEdit edit = OpenEdit(user);
    CustomStore working = saved;
    CustomLook look = EditableLook(std::nullopt, 0);
    look.SetPartColor("hair", Rgb{5, 5, 5});
    working.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon}, StorableLook(look));
    CHECK(edit.working().SetColor(0, 0, 3));
    fs::remove(save); // the save is gone: its write fails after the looks were written
    const ApplyOutcome outcome = ApplyAll(&edit, working, saved);
    CHECK(!outcome.ok() && outcome.rolled_back && FileBytes(CustomStorePath(user)) == SummerStore());

    // A recovered store goes back as it was too, cut record and all, though this build could not read it whole; the
    // copy it kept before replacing it stays.
    std::vector<uint8_t> cut = SummerStore();
    cut.resize(cut.size() - 3);
    WriteEditableSave(user, std::vector<uint8_t>(model.bytes().begin(), model.bytes().end()));
    WriteBytes(CustomStorePath(user), cut);
    CustomStore recovered(CustomStorePath(user));
    CHECK(!recovered.Load() && recovered.report().Recovered());
    SaveEdit second = OpenEdit(user);
    CustomStore pending = recovered;
    pending.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon}, StorableLook(look));
    CHECK(second.working().SetColor(0, 0, 3));
    fs::remove(save);
    const ApplyOutcome undone = ApplyAll(&second, pending, recovered);
    CHECK(!undone.ok() && undone.rolled_back && FileBytes(CustomStorePath(user)) == cut);
    const fs::path copy = CustomStoreCopyPath(CustomStorePath(user), cut);
    CHECK(FileBytes(copy) == cut);
    // The Editor sees the file as it really is again: recovered, with its problems and the copy already kept. The
    // working copy wrote the file before the rollback, so it is the one that must not keep calling it read.
    for (const CustomStore* store : {&pending, &recovered}) {
        CHECK(store->report().state == CustomStoreState::kRecovered && store->report().lost == 1 && store->report().loaded == 6);
        CHECK(store->report().copy == copy && !store->report().problems.empty() && !store->error().empty());
        CHECK(Contains(store->DescribeLoad(), "store recovered") && Contains(store->DescribeLoad(), "copy of the original kept"));
    }
    CHECK(AppearanceAvailabilityOf(true, true, true, pending.report().state).notice == LooksNotice::kRecovered);
    CHECK(pending.Get({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon}).has_value()); // the edit is still pending
    CHECK(!(pending == recovered) && recovered.entries().size() == 6);
    // So the next Apply checks the file again before replacing it: another launcher wrote it meanwhile, it is not replaced.
    WriteEditableSave(user, std::vector<uint8_t>(model.bytes().begin(), model.bytes().end()));
    WriteBytes(CustomStorePath(user), SummerStore());
    const ApplyOutcome changed = ApplyAll(nullptr, pending, recovered);
    CHECK(!changed.ok() && changed.custom_failed && FileBytes(CustomStorePath(user)) == SummerStore());
    CHECK(pending.error().find("changed on disk") != std::string::npos);
    // With the original back in place, the retry keeps the copy it made and writes the readable looks with the edit.
    WriteBytes(CustomStorePath(user), cut);
    SaveEdit third = OpenEdit(user);
    CHECK(third.working().SetColor(0, 0, 3));
    const ApplyOutcome retried = ApplyAll(&third, pending, recovered);
    CHECK(retried.ok() && retried.custom_written && FileBytes(copy) == cut);
    CHECK(recovered.report().state == CustomStoreState::kRead && recovered.report().copy == copy);
    CustomStore after_retry(CustomStorePath(user));
    CHECK(after_retry.Load() && after_retry.entries().size() == 7 && after_retry == pending);

    // A file set aside (unreadable, its copy kept) and then rolled back is unreadable again: saving needs Keep a Copy and
    // Start New once more, which reuses the copy already made.
    std::vector<uint8_t> newer = SummerStore();
    newer[4] = 9;
    WriteBytes(CustomStorePath(user), newer);
    CustomStore unreadable(CustomStorePath(user));
    CHECK(!unreadable.Load() && unreadable.SetAside());
    const fs::path aside = CustomStoreCopyPath(CustomStorePath(user), newer);
    CustomStore fresh = unreadable;
    fresh.AdoptFileState(unreadable);
    fresh.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon}, StorableLook(look));
    SaveEdit fourth = OpenEdit(user);
    CHECK(fourth.working().SetColor(0, 0, 2));
    fs::remove(save);
    const ApplyOutcome aside_undone = ApplyAll(&fourth, fresh, unreadable);
    CHECK(!aside_undone.ok() && aside_undone.rolled_back && FileBytes(CustomStorePath(user)) == newer && FileBytes(aside) == newer);
    for (const CustomStore* store : {&fresh, &unreadable}) {
        CHECK(store->report().state == CustomStoreState::kUnreadable && !store->Writable() && store->report().copy == aside);
    }
    CHECK(AppearanceAvailabilityOf(true, true, true, fresh.report().state).notice == LooksNotice::kUnreadable);
    CHECK(AppearanceAvailabilityOf(true, true, true, fresh.report().state).controls); // still editable
    const ApplyOutcome blocked = ApplyAll(nullptr, fresh, unreadable);
    CHECK(!blocked.ok() && blocked.custom_failed && FileBytes(CustomStorePath(user)) == newer);
    CHECK(unreadable.SetAside() && unreadable.report().copy == aside && FileBytes(aside) == newer);
    fresh.AdoptFileState(unreadable);
    CHECK(ApplyAll(nullptr, fresh, unreadable).ok() && unreadable.report().state == CustomStoreState::kRead);
    size_t copies = 0;
    for (const auto& entry : fs::directory_iterator(user)) copies += entry.path().filename().string().find(".kept-") != std::string::npos;
    CHECK(copies == 2); // the recovered original and the unreadable one, each kept once

    // No file before the Apply: rolled back to no file, and both stores say so.
    const fs::path empty_user = FreshStoreUser(base, "rollback_missing");
    const fs::path empty_save = WriteEditableSave(empty_user, std::vector<uint8_t>(model.bytes().begin(), model.bytes().end()));
    CustomStore none(CustomStorePath(empty_user));
    CHECK(none.Load() && none.report().state == CustomStoreState::kMissing);
    CustomStore first_look = none;
    first_look.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon}, StorableLook(look));
    SaveEdit fifth = OpenEdit(empty_user);
    CHECK(fifth.working().SetColor(0, 0, 2));
    fs::remove(empty_save);
    const ApplyOutcome none_undone = ApplyAll(&fifth, first_look, none);
    CHECK(!none_undone.ok() && none_undone.rolled_back && !fs::exists(CustomStorePath(empty_user)));
    CHECK(first_look.report().state == CustomStoreState::kMissing && none.report().state == CustomStoreState::kMissing);
}

// The game process draws the looks it can read even when others in the file are not readable.
void TestStoreRuntime(const fs::path& base) {
    const fs::path user = FreshStoreUser(base, "runtime");
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{1, 3}, {1, 3}}, true));
    const std::vector<uint8_t> partial = RawStore(kCustomStoreVersion, {
        {"CUSA10454|SAVEDATA00|0|0|1", 3, {{"hair", 1}}},
        {"CUSA10454|SAVEDATA00|0|1|1", 9, {{"hair", 1}}},
    });
    WriteBytes(CustomStorePath(user), partial);
    CustomStore store(CustomStorePath(user));
    CHECK(!store.Load() && store.entries().size() == 1);
    std::vector<std::string> notes;
    const std::vector<CustomInstance> planned = PlanCustomInstances(store, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes);
    CHECK(planned.empty() && notes.size() == 1 && notes[0].find("cannot be proven") != std::string::npos);
    CHECK(FileBytes(CustomStorePath(user)) == partial); // the game never writes the store
#ifdef DCP_SOURCE_DIR
    const std::string runtime = ReadSource("launcher/appearance_runtime.cpp");
    CHECK(runtime.find("if (store.Load()) planned") == std::string::npos);
    CHECK(runtime.find("if (!store.entries().empty()) planned = PlanCustomInstances(") != std::string::npos);
#endif
}

// The Appearance page itself: no store state gates the controls, the notice and its action are on the page, every new
// text has its Portuguese row, and the log names what was read and what the page offers.
void TestStorePage() {
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const std::string header = ReadSource("launcher/editor_page.h");
    CHECK(page.find("custom_error_") == std::string::npos && header.find("custom_error_") == std::string::npos);
    const std::string custom = FunctionBody(page, "void EditorPage::DrawCustom(");
    CHECK(custom.find("AppearanceAvailabilityOf(") != std::string::npos && custom.find("const bool editable = available.controls;") != std::string::npos);
    CHECK(custom.find("error()") == std::string::npos && custom.find("Writable()") == std::string::npos);
    const std::string appearance = FunctionBody(page, "void EditorPage::DrawAppearance(");
    CHECK(appearance.find("DrawLooksNotice(ui, look);") < appearance.find("DrawCustom(ui, character, look);"));
    const std::string notice = FunctionBody(page, "void EditorPage::DrawLooksNotice(");
    CHECK(notice.find("custom_saved_.SetAside()") < notice.find("custom_working_.AdoptFileState(custom_saved_)"));
    const std::string refresh = FunctionBody(page, "void EditorPage::Refresh(");
    CHECK(refresh.find("custom_saved_.Load();") < refresh.find("custom_working_ = custom_saved_;") && refresh.find("LogLooks(\"loaded\")") != std::string::npos);
    const std::string apply = FunctionBody(page, "void EditorPage::ApplyChanges(");
    CHECK(apply.find("Editor appearance: saved") != std::string::npos && apply.find("Editor appearance: save failed") != std::string::npos);
    CHECK(apply.find("if (looks_changed && outcome.rolled_back) LogLooks(\"rolled back\");") != std::string::npos);
    const std::string rollback = ReadSource("launcher/save_edit.cpp");
    CHECK(rollback.find("working.RefreshFileState(copy);") < rollback.find("saved.RefreshFileState(copy);"));
    CHECK(page.find("Saved custom looks could not be read.") == std::string::npos);
    const std::string portuguese = ReadSource("launcher/localization/pt_br_ui_text.cpp");
    size_t texts = 0;
    for (const std::string& body : {notice, apply}) {
        for (size_t at = body.find("Tr(\""); at != std::string::npos; at = body.find("Tr(\"", at + 4)) {
            const size_t end = body.find("\")", at + 4);
            const std::string english = body.substr(at + 4, end - at - 4);
            if (english.find("Saved looks") == std::string::npos && english.find("copy") == std::string::npos &&
                english.find("costume") == std::string::npos && english.find("Copy") == std::string::npos) continue;
            ++texts;
            if (portuguese.find("\n" + english + "\t") == std::string::npos) std::printf("no Portuguese row: %s\n", english.c_str());
            CHECK(portuguese.find("\n" + english + "\t") != std::string::npos);
        }
    }
    CHECK(texts >= 9);
    CHECK(portuguese.find("\nKeep a Copy and Start New\tGuardar c\xC3\xB3pia e come\xC3\xA7" "ar de novo\n") != std::string::npos);
    localization::SetActiveLanguage("brazilian_portuguese");
    CHECK(std::string(Tr("Keep a Copy and Start New")) == "Guardar c\xC3\xB3pia e come\xC3\xA7" "ar de novo");
    localization::SetActiveLanguage("english");
    CHECK(std::string(Tr("Keep a Copy and Start New")) == "Keep a Copy and Start New");
#endif
}

void TestAppearanceStore(const fs::path& base) {
    TestSummerStoreReads();
    TestAppearanceAvailability();
    TestStoreMissingEmptyAndValid(base);
    TestStoreUnreadable(base);
    TestStoreRecovery(base);
    TestStoreAccessFailures(base);
    TestStoreEditorActions(base);
    TestStoreRollback(base);
    TestStoreRuntime(base);
    TestStorePage();
}

void TestApplyAll(const fs::path& base) {
    const fs::path user = base / "apply_user";
    const SaveModel model = ModelWithColors({{1, 0}, {4, 2}});
    const std::vector<uint8_t> original(model.bytes().begin(), model.bytes().end());
    const fs::path file = WriteEditableSave(user, original);
    CustomStore saved(CustomStorePath(user));
    CHECK(saved.Load());
    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon};

    // Save and sidecar together.
    SaveEdit edit = OpenEdit(user);
    CustomStore working = saved;
    CustomLook look{true, 0, {}};
    look.Edit("hair").color = Rgb{200, 40, 40};
    working.Set(key, look);
    CHECK(edit.working().SetColor(0, 0, 2));
    ApplyOutcome outcome = ApplyAll(&edit, working, saved);
    CHECK(outcome.ok() && outcome.custom_written && outcome.save == SaveEdit::Result::kApplied);
    CHECK(saved == working && !edit.dirty());
    CHECK(SaveModel::FromFile(file).Character(0, 0)->color == 2);
    CustomStore on_disk(CustomStorePath(user));
    CHECK(on_disk.Load() && on_disk == working);

    // Sidecar only: the save is untouched.
    std::vector<uint8_t> before;
    CHECK(ReadBytes(file, before));
    look.Edit("hair").hidden = true;
    working.Set(key, look);
    outcome = ApplyAll(&edit, working, saved);
    CHECK(outcome.ok() && outcome.save == SaveEdit::Result::kNothingToApply && saved == working);
    std::vector<uint8_t> after;
    CHECK(ReadBytes(file, after) && after == before);

    // The save cannot be written: the sidecar goes back to what it was and nothing reports applied.
    const CustomStore committed = saved;
    look.Edit("hair").color = Rgb{1, 2, 3};
    working.Set(key, look);
    CHECK(edit.working().SetColor(0, 0, 4));
    fs::remove(file);
    outcome = ApplyAll(&edit, working, saved);
    CHECK(!outcome.ok() && outcome.save == SaveEdit::Result::kStale && outcome.rolled_back && !outcome.custom_written);
    CHECK(saved == committed);
    CustomStore restored(CustomStorePath(user));
    CHECK(restored.Load() && restored == committed);
}

bool GoldNativeReaderIn(const fs::path& eboot) {
    std::vector<uint8_t> file;
    if (!ReadBytes(eboot, file)) return false;
    const scan::ExecutableInfo info = scan::ParseExecutable(file);
    if (!info.valid || !info.mappable) return false;
    scan::MappedImage image;
    std::string error;
    if (!scan::MapExecutable(file, info, 0, image, error)) return false;
    size_t total = 0;
    const auto reader = scan::FindPattern(image, "8B 80 38 F2 0A 00 5D C3", 4, total);
    const auto add = scan::FindPattern(image, "41 03 86 38 F2 0A 00", 4, total);
    const auto store = scan::FindPattern(image, "41 89 86 38 F2 0A 00", 4, total);
    const auto cap = scan::FindPattern(image, "3D FF E0 F5 05", 4, total);
    const auto cap_mov = scan::FindPattern(image, "B9 FF E0 F5 05", 4, total);
    return !reader.empty() && !add.empty() && !store.empty() && !cap.empty() && !cap_mov.empty();
}

bool TestGoldNativeReader() {
#ifdef DCP_SOURCE_DIR
    const fs::path source = DCP_SOURCE_DIR;
    int checked = 0;
    for (const fs::path& eboot : {source / "game" / "extracted" / "base" / "eboot.bin",
                                  source / "game" / "prepared" / "CUSA10209-1.00" / "eboot.bin"}) {
        if (!fs::exists(eboot)) continue;
        if (!GoldNativeReaderIn(eboot)) return false;
        ++checked;
    }
    return checked > 0;
#else
    return true;
#endif
}

void TestGoldEditing(const fs::path& base) {
    const fs::path user = base / "gold_user";
    const SaveModel model = ModelWithColors({{1, 0}, {4, 2}});
    const std::vector<uint8_t> original(model.bytes().begin(), model.bytes().end());
    const fs::path file = WriteEditableSave(user, original);

    SaveEdit edit = OpenEdit(user);
    CHECK(edit.persisted().Slot(0)->gold == 100);
    CHECK(edit.persisted().Slot(1)->gold == 7757);
    const CharacterView before = *edit.persisted().Character(0, 0);

    CHECK(edit.working().SetGold(0, 2356557));
    CHECK(edit.Apply() == SaveEdit::Result::kApplied);
    std::vector<uint8_t> on_disk;
    CHECK(ReadBytes(file, on_disk));
    CHECK(ReadU32At(on_disk, kDataSlotGoldOffset) == 2356557);
    const SaveModel reopened = SaveModel::FromFile(file);
    CHECK(reopened.valid() && reopened.crc_valid());
    CHECK(reopened.Slot(0)->gold == 2356557);
    CHECK(reopened.Slot(1)->gold == 7757);
    CHECK(reopened.Character(0, 0)->name == before.name);
    CHECK(reopened.Character(0, 0)->difficulty == before.difficulty);
    CHECK(reopened.Character(0, 0)->level_stored == before.level_stored);
    CHECK(reopened.Character(0, 0)->skill_points == before.skill_points);
    CHECK(reopened.Character(0, 0)->hp_current == before.hp_current);
    CHECK(reopened.Character(0, 0)->hp_max == before.hp_max);
    CHECK(reopened.Character(0, 0)->stats == before.stats);

    // The value belongs to the DATA slot, not the selected character: character B reads the same field.
    CHECK(reopened.Character(0, 1) && reopened.Slot(0)->gold == 2356557);

    SaveEdit discarded = OpenEdit(user);
    CHECK(discarded.working().SetGold(0, 999));
    discarded.Discard();
    CHECK(discarded.working().Slot(0)->gold == 2356557);
    CHECK(SaveModel::FromFile(file).Slot(0)->gold == 2356557);

    SaveEdit minimum = OpenEdit(user);
    CHECK(minimum.working().SetGold(0, 0));
    CHECK(minimum.Apply() == SaveEdit::Result::kApplied);
    CHECK(SaveModel::FromFile(file).Slot(0)->gold == 0);

    SaveEdit maximum = OpenEdit(user);
    CHECK(maximum.working().SetGold(0, kMaxGold));
    CHECK(maximum.Apply() == SaveEdit::Result::kApplied);
    std::vector<uint8_t> max_bytes;
    CHECK(ReadBytes(file, max_bytes));
    CHECK(ReadU32At(max_bytes, kDataSlotGoldOffset) == uint32_t(kMaxGold));
    CHECK(SaveModel::FromFile(file).Slot(0)->gold == uint32_t(kMaxGold));

    SaveEdit clamped = OpenEdit(user);
    CHECK(!clamped.working().SetGold(0, uint32_t(kMaxGold) + 1));
    CHECK(ClampNumber(123456789, kGoldRange) == kMaxGold);
    CHECK(ParseNumber("999999999999", kGoldRange) == kMaxGold);
    CHECK(TestGoldNativeReader());
}

void TestRecolor() {
    const Rgb target{110, 130, 170};
    const float part_luma = 120.0f;
    const std::array<uint8_t, 4> dark{90, 80, 70, 200}, light{170, 160, 140, 77};
    const std::array<uint8_t, 4> a = Recolor(dark, target, part_luma), b = Recolor(light, target, part_luma);
    CHECK(a[3] == 200 && b[3] == 77); // alpha kept
    // The shading survives: the luma difference between two texels is kept within rounding.
    const float in = Luma(light[0], light[1], light[2]) - Luma(dark[0], dark[1], dark[2]);
    const float out = Luma(b[0], b[1], b[2]) - Luma(a[0], a[1], a[2]);
    CHECK(std::fabs(in - out) < 2.0f);
    // A texel at the part's mean luma becomes the target colour.
    const std::array<uint8_t, 4> mean = Recolor({120, 120, 120, 255}, target, 120.0f);
    CHECK(mean[0] == 110 && mean[1] == 130 && mean[2] == 170);
    CHECK(std::fabs(Luma(a[0], a[1], a[2]) - Luma(dark[0], dark[1], dark[2]) - (Luma(110, 130, 170) - part_luma)) < 1.5f);
}

void TestBc7Encode() {
    uint8_t solid[64], block[16], back[64];
    for (int t = 0; t < 16; ++t) {
        solid[t * 4] = 130; solid[t * 4 + 1] = 40; solid[t * 4 + 2] = 220; solid[t * 4 + 3] = 255;
    }
    EncodeBc7Block(solid, block);
    DecodeBc7Block(block, back);
    int solid_error = 0;
    for (int i = 0; i < 64; ++i) solid_error = std::max(solid_error, std::abs(int(solid[i]) - int(back[i])));
    CHECK(solid_error <= 1); // one p-bit is shared by an endpoint's four channels
    uint8_t ramp[64];
    for (int t = 0; t < 16; ++t) {
        ramp[t * 4] = uint8_t(t * 16); ramp[t * 4 + 1] = uint8_t(255 - t * 12); ramp[t * 4 + 2] = 90; ramp[t * 4 + 3] = uint8_t(255 - t * 8);
    }
    EncodeBc7Block(ramp, block);
    DecodeBc7Block(block, back);
    int worst = 0;
    for (int i = 0; i < 64; ++i) worst = std::max(worst, std::abs(int(ramp[i]) - int(back[i])));
    CHECK(worst <= 4);
    // A part hidden beside one still seen, the hidden texels padded with the colours beside them: the hidden texels come
    // back fully transparent and the seen ones fully opaque, close to their colour.
    uint8_t edge[64];
    for (int t = 0; t < 16; ++t) {
        const bool hidden = (t & 3) < 2 || t == 6;
        const uint8_t shade = uint8_t(60 + (t >> 2) * 40);
        edge[t * 4] = uint8_t(150 + (t & 3) * 20); edge[t * 4 + 1] = shade; edge[t * 4 + 2] = uint8_t(255 - shade); edge[t * 4 + 3] = hidden ? 0 : 255;
    }
    EncodeBc7Block(edge, block);
    DecodeBc7Block(block, back);
    int color_error = 0;
    for (int t = 0; t < 16; ++t) {
        CHECK(back[t * 4 + 3] == edge[t * 4 + 3]);
        if (!edge[t * 4 + 3]) continue;
        for (int c = 0; c < 3; ++c) color_error = std::max(color_error, std::abs(int(edge[t * 4 + c]) - int(back[t * 4 + c])));
    }
    CHECK(color_error <= 48);
}

void TestCustomParts() {
    for (const CharacterClass klass : kCharacterClasses) {
        const std::span<const CustomPart> parts = CustomPartsOf(klass);
        CHECK(parts.size() >= 4);
        uint16_t all = 0;
        for (const CustomPart& part : parts) {
            CHECK((part.regions != 0 || part.HasPieces() || part.weapon >= 0) && (all & part.regions) == 0); // a region belongs to one part
            all |= part.regions;
            CHECK(FindCustomPart(klass, part.key) == &part);
            for (uint8_t r = 1; r <= kRegionCount; ++r) {
                if (part.regions >> (r - 1) & 1) CHECK(PartOfRegion(klass, r) == &part);
            }
        }
        // Every learned region is editable, except where only pieces own it: the Wizard's spell effects and spellbook share
        // colours with the robe, and the Elf's hair, eyes, laces and accessories share colour clusters with cloth.
        const uint16_t effects = klass == CharacterClass::kWizard ? uint16_t(0xFF) : klass == CharacterClass::kElf ? uint16_t(0x74) : uint16_t(0);
        CHECK(all == uint16_t(((1u << kRegionCount) - 1) & ~effects));
        CHECK(PartOfRegion(klass, 0) == nullptr && PartOfRegion(klass, kRegionCount + 1) == nullptr);
    }
    CHECK(FindCustomPart(CharacterClass::kAmazon, "hair") && FindCustomPart(CharacterClass::kSorceress, "hair"));
    CHECK(FindCustomPart(CharacterClass::kFighter, "armor") && FindCustomPart(CharacterClass::kDwarf, "beard") &&
          FindCustomPart(CharacterClass::kElf, "hood") && FindCustomPart(CharacterClass::kWizard, "robe"));
}

void TestRegionMapFile() {
    RegionMap map{4, 3, {0, 1, 1, 1, 2, 2, 0, 0, 8, 8, 8, 3}, {}};
    const std::vector<uint8_t> bytes = SerializeRegionMap(map, "game");
    const std::optional<RegionMap> back = ParseRegionMap(bytes, "game");
    CHECK(back && back->width == 4 && back->height == 3 && back->region == map.region);
    CHECK(!ParseRegionMap(bytes, "other game")); // made for other game files: learned again
    std::vector<uint8_t> broken = bytes;
    broken.resize(broken.size() - 1);
    CHECK(!ParseRegionMap(broken, "game"));
}

// The installed USA game: Custom on one class, every part, through the preview and the in-game atlas.
void TestRealCustom(const fs::path& base, const fs::path& source_dir, CharacterClass klass) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    std::error_code ec;
    if (!fs::is_regular_file(app0 / "DRACRO.CPK", ec)) {
        std::printf("installed game not present, skipping the custom appearance check\n");
        return;
    }
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = base / "learn_cache" / std::string(ClassName(klass));
    fs::remove_all(sources.cache_dir);
    CharacterArt art(sources);
    CpkArchive cpk;
    CHECK(cpk.Open(app0 / "DRACRO.CPK"));
    {
        const std::vector<RegionMap>* maps = art.Regions(klass);
        CHECK(maps != nullptr && maps->size() == BodySurfacesOf(klass).size());
        if (!maps) return;
        std::vector<std::vector<uint8_t>> packs;
        for (int color = 0; color < kNativeColorCount; ++color) {
            packs.push_back(cpk.Read(*cpk.Find(AtlasName(klass, color))));
            for (const BodySurface& body : BodySurfacesOf(klass)) CHECK(ReadFtxSurface(packs.back(), body.surface).has_value());
        }
        // Learned once, then read back identically from the cache.
        CharacterArt cached(sources);
        const std::vector<RegionMap>* again = cached.Regions(klass);
        CHECK(again && again->size() == maps->size() && std::ranges::equal(*again, *maps, [](const RegionMap& a, const RegionMap& b) {
            return a.width == b.width && a.height == b.height && a.region == b.region && a.pieces == b.pieces;
        }));
        CopyRegionFiles(sources.cache_dir, g_region_store, klass);

        const SpriteImage native = *art.Preview(klass, 0);
        std::map<std::string_view, size_t> visible;
        for (int y = 0; y < native.height; ++y) {
            for (int x = 0; x < native.width; ++x) {
                if (const CustomPart* part = art.PartAt(klass, native, x, y)) ++visible[part->key];
            }
        }
        CHECK(visible.size() >= 3); // several regions resolve from clicks on the figure
        size_t tested = 0;
        for (const CustomPart& part : CustomPartsOf(klass)) {
            if (part.weapon >= 0) continue;
            size_t texels = 0;
            const uint16_t piece_bit = PieceBitOf(klass, part);
            for (const RegionMap& map : *maps) {
                for (const uint8_t r : map.region) texels += r && (part.regions >> (r - 1) & 1);
                for (const uint16_t pieces : map.pieces) texels += (pieces & piece_bit) != 0;
            }
            CHECK(texels > 0);
            if (visible[part.key] < 200 || tested >= 2) continue;
            ++tested;
            for (int color = 0; color < kNativeColorCount; ++color) {
                const SpriteImage before = *art.Preview(klass, color);
                CustomLook look{true, uint8_t(color), {}};
                look.Edit(part.key).color = Rgb{40, 160, 90};
                const SpriteImage recolored = *art.CustomPreview(klass, color, look);
                CustomLook gone{true, uint8_t(color), {}};
                gone.Edit(part.key).hidden = true;
                const SpriteImage hidden = *art.CustomPreview(klass, color, gone);
                size_t alpha_changed = 0, changed = 0, untouched_changed = 0, still_shown = 0;
                for (size_t p = 0; p < before.layer.size(); ++p) {
                    int to_recolored = 0, to_hidden = 0;
                    for (int c = 0; c < 4; ++c) {
                        to_recolored = std::max(to_recolored, std::abs(int(before.rgba[p * 4 + c]) - int(recolored.rgba[p * 4 + c])));
                        to_hidden = std::max(to_hidden, std::abs(int(before.rgba[p * 4 + c]) - int(hidden.rgba[p * 4 + c])));
                    }
                    alpha_changed += before.rgba[p * 4 + 3] != recolored.rgba[p * 4 + 3];
                    changed += to_recolored > 1;
                    untouched_changed += to_recolored > 1 && to_hidden == 0;
                    still_shown += art.PartAt(klass, hidden, int(p % size_t(hidden.width)), int(p / size_t(hidden.width))) == &part;
                }
                CHECK(alpha_changed == 0);               // recolouring keeps alpha
                CHECK(changed >= visible[part.key] / 2); // the part changes
                CHECK(untouched_changed * 20 <= visible[part.key] + 20); // pixels the part does not reach stay
                CHECK(still_shown * 50 <= visible[part.key] + 50);       // hidden: only filtered edges remain
            }
            // The in-game atlas: same shader, only touched blocks re-encoded, the rest byte-identical.
            CustomLook look{true, 0, {}};
            look.Edit(part.key).color = Rgb{40, 160, 90};
            CHECK(CustomizeAtlas(packs[0], *maps, klass, CustomLook{true, 0, {}}) == packs[0]);
            const std::optional<std::vector<uint8_t>> custom = CustomizeAtlas(packs[0], *maps, klass, look);
            CHECK(custom && *custom != packs[0]);
            if (!custom) continue;
            const BodySurface body = BodySurfacesOf(klass).front();
            const RegionMap& map = maps->front();
            const std::optional<FtxSurfaceLayout> layout = FtxLayoutOf(packs[0], body.surface);
            const std::optional<FtxSurface> original = ReadFtxSurface(packs[0], body.surface);
            const std::optional<FtxSurface> second = ReadFtxSurface(packs[0], body.surface);
            const std::optional<FtxSurface> served = ReadFtxSurface(*custom, body.surface);
            const LookShader preview(klass, look, map, [&](int x, int y) { return original->Texel(x, y); });
            const LookShader runtime(klass, look, map, [&](int x, int y) { return second->Texel(x, y); });
            uint64_t preview_hash = 1469598103934665603ull, runtime_hash = preview_hash;
            double error = 0.0;
            size_t samples = 0, outside = 0;
            for (int by = 0; by < layout->height / 4; by += 3) {
                for (int bx = 0; bx < layout->width / 4; bx += 3) {
                    bool touched = false;
                    for (int t = 0; t < 16; ++t) touched |= preview.ChangesAt(bx * 4 + (t & 3), by * 4 + (t >> 2));
                    const size_t at = FtxBlockOffset(*layout, bx, by);
                    if (!touched) {
                        outside += std::memcmp(packs[0].data() + at, custom->data() + at, 16) != 0;
                        continue;
                    }
                    for (int t = 0; t < 16; ++t) {
                        const int x = bx * 4 + (t & 3), y = by * 4 + (t >> 2);
                        std::array<uint8_t, 4> a = original->Texel(x, y), b = second->Texel(x, y);
                        preview.ApplyAt(x, y, a);
                        runtime.ApplyAt(x, y, b);
                        for (int c = 0; c < 4; ++c) {
                            preview_hash = (preview_hash ^ a[c]) * 1099511628211ull;
                            runtime_hash = (runtime_hash ^ b[c]) * 1099511628211ull;
                        }
                        const std::array<uint8_t, 4> s = served->Texel(x, y);
                        for (int c = 0; c < 4; ++c) error += std::abs(int(s[c]) - int(a[c]));
                        samples += 4;
                    }
                }
            }
            CHECK(preview_hash == runtime_hash);
            CHECK(outside == 0);
            CHECK(samples > 0 && error / double(samples) < 4.0); // BC7 re-encoding stays close to the preview
        }
        CHECK(tested >= 1);
        // Custom over every base preset gives a different picture.
        std::set<uint64_t> looks;
        const CustomPart& first = CustomPartsOf(klass).front();
        for (int color = 0; color < kNativeColorCount; ++color) {
            CustomLook look{true, uint8_t(color), {}};
            look.Edit(first.key).color = Rgb{200, 60, 60};
            looks.insert(Fnv1a(art.CustomPreview(klass, color, look)->rgba));
        }
        CHECK(looks.size() == size_t(kNativeColorCount));
    }
}

// The game's identity block of a saved character: account bytes, a serial per character, the DATA slot last.
std::array<uint8_t, kCharIdentityBytes> IdentityFor(int slot, uint8_t serial) {
    return {0x02, 0xdc, 0x50, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, serial, 0x00, 0x00, 0x00, 0x00, uint8_t(slot)};
}

// Characters of DATA 1 as {class, preset}, each with its own identity (serials 0x1d, 0x1e, ...).
std::vector<uint8_t> SaveWithCharacters(const std::vector<std::vector<int>>& rows, bool identities = true) {
    std::vector<uint8_t> bytes = MakeSyntheticSave();
    for (size_t character = 0; character < rows.size(); ++character) {
        const size_t record = RecordOffset(0, int(character));
        if (character >= 2) SetCharacter(bytes, 0, int(character), "Extra", 200, 3, 2);
        bytes[record + kCharClass] = uint8_t(rows[character][0]);
        bytes[record + kCharColor] = uint8_t(rows[character][1]);
        if (identities) {
            const auto identity = IdentityFor(0, uint8_t(0x1d + character));
            std::memcpy(bytes.data() + record + kCharIdentity, identity.data(), identity.size());
        }
    }
    PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
    return bytes;
}

CustomLook HairLook(Rgb color) {
    CustomLook look{true, 3, {}};
    look.Edit("hair").color = color;
    return look;
}

void TestInstanceKeys() {
    const CustomLook blue = HairLook({30, 90, 230}), red = HairLook({200, 0, 0});
    CHECK(CustomLookHash(blue) == CustomLookHash(HairLook({30, 90, 230})));
    CHECK(CustomLookHash(blue) != CustomLookHash(red));
    CustomLook hidden = blue;
    hidden.Edit("hair").hidden = true;
    CHECK(CustomLookHash(hidden) != CustomLookHash(blue));
    CustomInstanceKey key{0, 0, CharacterClass::kAmazon, 3, CustomLookHash(blue)};
    const std::string entry = CustomInstanceEntry(key);
    CHECK(entry.rfind("PLAYER/AMAZON03_D1C01_", 0) == 0 && entry.size() == std::string("PLAYER/AMAZON03_D1C01_12345678.FTX").size());
    CHECK(entry.substr(entry.size() - 4) == ".FTX");
    CHECK(key.Text().rfind("DATA 1 slot 1 Amazon colour 3 look ", 0) == 0);
    CustomInstanceKey other_slot = key;
    other_slot.character_slot = 1;
    CustomInstanceKey other_data = key;
    other_data.data_slot = 2;
    CustomInstanceKey other_look = key;
    other_look.look_hash = CustomLookHash(red);
    CustomInstanceKey other_base = key;
    other_base.base = 2;
    std::set<std::string> entries{entry};
    for (const CustomInstanceKey& changed : {other_slot, other_data, other_look, other_base}) {
        CHECK(changed != key);
        entries.insert(CustomInstanceEntry(changed));
    }
    CHECK(entries.size() == 5); // DATA slot, character slot, preset and look each make another instance
    CHECK(CustomInstanceEntry(other_base).rfind("PLAYER/AMAZON02_D1C01_", 0) == 0);
    CHECK(CustomInstanceEntry({0, 0, CharacterClass::kAmazon, 7, 1}).empty());
}

// A look belongs to the character's identity, never to its slot, class, colour or name alone.
void TestLooksBelongToCharacters(const fs::path& base) {
    const fs::path user = base / "owned_looks";
    fs::remove_all(user);
    const CustomKey slot0{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon};
    const CustomLook blue = HairLook({30, 90, 230}), red = HairLook({200, 0, 0});
    const auto first = IdentityFor(0, 0x1d), second = IdentityFor(0, 0x1e), recreated = IdentityFor(0, 0x21);

    // The owner's look, saved and read back as version 4 next to a look from before identities.
    CustomStore store(CustomStorePath(user));
    CustomLook owned = blue;
    owned.identity = first;
    store.Set(slot0, owned);
    store.Set({"CUSA10454", "SAVEDATA00", 0, 5, CharacterClass::kElf}, red);
    CHECK(store.Save());
    CustomStore reread(CustomStorePath(user));
    CHECK(reread.Load() && reread.report().version == kCustomStoreIdentityVersion && reread == store);
    CHECK(reread.Get(slot0, first) == owned && !reread.Get(slot0) && !reread.Get(slot0, recreated));
    CHECK(reread.Find(slot0, first) == owned && !reread.Find(slot0, recreated));
    CHECK(!reread.Find({"CUSA10454", "SAVEDATA00", 0, 5, CharacterClass::kElf}, recreated)); // legacy: never by slot

    // A character deleted and created again in the same slot, same class and colour: native, and the old look is kept.
    CustomLook other = red;
    other.identity = recreated;
    store.Set(slot0, other);
    CHECK(store.Get(slot0, first) == owned && store.Get(slot0, recreated) == other && store.entries().size() == 3);
    CustomLook cleared{false, 3, {}};
    cleared.identity = recreated;
    store.Set(slot0, cleared);
    CHECK(store.Get(slot0, first) == owned && !store.Get(slot0, recreated));

    // The same character at another record of its DATA slot keeps its look; another DATA slot, folder or title does not
    // (identities repeat across containers).
    CHECK(store.Find({"CUSA10454", "SAVEDATA00", 0, 3, CharacterClass::kAmazon}, first) == owned);
    CHECK(!store.Find({"CUSA10454", "SAVEDATA00", 1, 0, CharacterClass::kAmazon}, first));
    CHECK(!store.Find({"CUSA10454", "SAVEDATA01", 0, 0, CharacterClass::kAmazon}, first));
    CHECK(!store.Find({"CUSA10209", "SAVEDATA00", 0, 0, CharacterClass::kAmazon}, first));
    CHECK(!store.Find({"CUSA10454", "SAVEDATA00", 0, 3, CharacterClass::kFighter}, first));
    CHECK(!store.Find(slot0, std::array<uint8_t, kCharIdentityBytes>{}));

    // The runtime: two Amazons of the same colour, one owning a look; the other, then a renamed owner and a restart.
    std::vector<uint8_t> bytes = SaveWithCharacters({{1, 3}, {1, 3}});
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", bytes);
    CustomStore runtime(CustomStorePath(user));
    runtime.Set(slot0, owned);
    std::vector<std::string> notes;
    std::vector<CustomInstance> planned = PlanCustomInstances(runtime, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes);
    CHECK(planned.size() == 1 && planned[0].key == slot0 && planned[0].identity == first);
    SetCharacter(bytes, 0, 0, "Renamed", 200, 3, 2);
    bytes[RecordOffset(0, 0) + kCharClass] = uint8_t(CharacterClass::kAmazon);
    bytes[RecordOffset(0, 0) + kCharColor] = 3;
    PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", bytes);
    planned = PlanCustomInstances(runtime, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes);
    CHECK(planned.size() == 1 && planned[0].identity == first && planned[0].look == owned);

    // The slot reused: the new character there starts native whatever the store holds for the old one.
    const size_t record = RecordOffset(0, 0);
    std::memcpy(bytes.data() + record + kCharIdentity, recreated.data(), recreated.size());
    PutU32(bytes, kSaveCrcOffset, SaveCrc32(bytes));
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", bytes);
    CHECK(PlanCustomInstances(runtime, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes).empty());

    // A look from before identities names only a slot. A new character there can share the class and colour, so it is
    // kept in the file, undrawn, and never given to the character now there.
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{1, 3}, {1, 0}}));
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user, "CUSA10454");
    CustomStore legacy(CustomStorePath(user));
    legacy.Set(slot0, blue);
    legacy.Set({"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kAmazon}, red);
    legacy.Set({"CUSA10454", "SAVEDATA00", 0, 7, CharacterClass::kAmazon}, red);
    CHECK(LegacyLookNotes(legacy).size() == 3 && legacy.entries().size() == 3);
    for (const auto& [key, look] : legacy.entries()) CHECK(!look.Bound());
    CHECK(!legacy.Get(slot0, first) && legacy.Get(slot0).has_value());
    CHECK(!legacy.Get({"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kAmazon}, second));
    notes.clear();
    planned = PlanCustomInstances(legacy, saves, "CUSA10454", notes);
    CHECK(planned.empty() && notes.size() == 3);
}

void TestRuntimeInstances(const fs::path& base) {
    const fs::path user = base / "runtime_user";
    fs::remove_all(user);
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{1, 3}, {1, 3}, {1, 3}}));
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user, "CUSA10454");
    CustomStore store(CustomStorePath(user));
    std::vector<std::string> notes;
    CHECK(PlanCustomInstances(store, saves, "CUSA10454", notes).empty()); // no sidecar: native

    const CustomKey first{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon};
    const CustomKey second{"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kAmazon};
    const CustomKey third{"CUSA10454", "SAVEDATA00", 0, 2, CharacterClass::kAmazon};
    CustomLook blue = HairLook({30, 90, 230}), red = HairLook({200, 0, 0});
    blue.identity = IdentityFor(0, 0x1d);
    red.identity = IdentityFor(0, 0x1e);
    store.Set(first, blue);
    std::vector<CustomInstance> planned = PlanCustomInstances(store, saves, "CUSA10454", notes);
    CHECK(planned.size() == 1 && planned[0].key == first && planned[0].instance.base == 3);
    CHECK(planned.size() == 1 && planned[0].identity == IdentityFor(0, 0x1d));
    CHECK(PlanCustomInstances(store, saves, "CUSA07001", notes).empty());

    CustomLook disabled = blue;
    disabled.enabled = false;
    store.Set(first, disabled);
    CHECK(PlanCustomInstances(store, saves, "CUSA10454", notes).empty()); // Native chosen: edits kept, not served

    // Two Amazons on the same preset with different looks: both custom, each on its own atlas.
    store.Set(first, blue);
    store.Set(second, red);
    notes.clear();
    planned = PlanCustomInstances(store, saves, "CUSA10454", notes);
    CHECK(planned.size() == 2 && notes.empty());
    if (planned.size() == 2) {
        CHECK(planned[0].entry != planned[1].entry && planned[0].identity != planned[1].identity);
        CHECK(planned[0].instance.base == planned[1].instance.base && planned[0].instance.klass == planned[1].instance.klass);
        CHECK(planned[0].look.parts == blue.parts && planned[1].look.parts == red.parts);
        CHECK(planned[0].look.identity == planned[0].identity && planned[1].look.identity == planned[1].identity);
    }
    // The same look on two characters is still two instances: nothing is shared between characters.
    store.Set(second, blue);
    planned = PlanCustomInstances(store, saves, "CUSA10454", notes);
    CHECK(planned.size() == 2 && planned[0].entry != planned[1].entry);
    // Three of a kind: two custom looks, the third stays native.
    store.Set(second, red);
    planned = PlanCustomInstances(store, saves, "CUSA10454", notes);
    CHECK(planned.size() == 2);
    for (const CustomInstance& instance : planned) CHECK(!(instance.key == third));
    // Planning again gives the same instances.
    const std::vector<CustomInstance> again = PlanCustomInstances(store, saves, "CUSA10454", notes);
    CHECK(again.size() == planned.size() && again[0].entry == planned[0].entry && again[1].entry == planned[1].entry);

    const CustomKey wrong_class{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kWizard};
    CustomStore mismatched(CustomStorePath(user));
    mismatched.Set(wrong_class, blue);
    CHECK(PlanCustomInstances(mismatched, saves, "CUSA10454", notes).empty());

    // A save without identities cannot be told apart in the game: native.
    const fs::path blank_user = base / "runtime_blank";
    fs::remove_all(blank_user);
    WriteSaveFor(blank_user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{1, 3}, {1, 3}}, false));
    notes.clear();
    CHECK(PlanCustomInstances(store, DiscoverSaves(blank_user, "CUSA10454"), "CUSA10454", notes).empty());

    // One character saved in two folders: one look serves it, two different looks leave it native.
    const fs::path twice = base / "runtime_twice";
    fs::remove_all(twice);
    WriteSaveFor(twice, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{1, 3}}));
    WriteSaveFor(twice, "CUSA10454", "SAVEDATA01", SaveWithCharacters({{1, 3}}));
    const std::vector<DiscoveredSave> both = DiscoverSaves(twice, "CUSA10454");
    CustomStore copies(CustomStorePath(twice));
    copies.Set(first, blue);
    copies.Set({"CUSA10454", "SAVEDATA01", 0, 0, CharacterClass::kAmazon}, blue);
    CHECK(PlanCustomInstances(copies, both, "CUSA10454", notes).size() == 1);
    CustomLook other = HairLook({200, 0, 0});
    other.identity = blue.identity;
    copies.Set({"CUSA10454", "SAVEDATA01", 0, 0, CharacterClass::kAmazon}, other);
    notes.clear();
    CHECK(PlanCustomInstances(copies, both, "CUSA10454", notes).empty() && !notes.empty());

    // The same identity and name in two containers that do not hold the same characters are two characters: each keeps
    // its own look instead of one being dropped as a copy.
    const fs::path split = base / "runtime_split";
    fs::remove_all(split);
    WriteSaveFor(split, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{1, 3}, {1, 3}}));
    WriteSaveFor(split, "CUSA10454", "SAVEDATA01", SaveWithCharacters({{1, 3}}));
    const std::vector<DiscoveredSave> split_saves = DiscoverSaves(split, "CUSA10454");
    CustomStore separate(CustomStorePath(split));
    separate.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon}, blue);
    separate.Set({"CUSA10454", "SAVEDATA01", 0, 0, CharacterClass::kAmazon}, other);
    const std::vector<CustomInstance> both_looks = PlanCustomInstances(separate, split_saves, "CUSA10454", notes);
    CHECK(both_looks.size() == 2 && both_looks[0].entry != both_looks[1].entry);
}

// ---- the hooks, on records and units laid out in host memory as the game lays them out ----

struct FakeCharacter {
    std::vector<uint8_t> record = std::vector<uint8_t>(0x200, 0);
    std::vector<uint8_t> unit = std::vector<uint8_t>(0xb00, 0);
    std::vector<uint8_t> owner = std::vector<uint8_t>(0x3a00, 0);
    FakeCharacter(int klass, int color, const std::array<uint8_t, kCharIdentityBytes>& identity) {
        record[APPEARANCE_RECORD_CLASS] = uint8_t(klass);
        record[APPEARANCE_RECORD_COLOR] = uint8_t(color);
        std::memcpy(record.data() + APPEARANCE_RECORD_IDENTITY, identity.data(), identity.size());
        unit[0xcb] = uint8_t(klass);
        unit[0xcc] = uint8_t(color);
        const uint64_t unit_address = Address(unit);
        std::memcpy(owner.data() + 0x9b8, &unit_address, 8);
        const uint16_t class_word = uint16_t(klass);
        std::memcpy(owner.data() + 0x39e0, &class_word, 2);
    }
    static uint64_t Address(const std::vector<uint8_t>& bytes) { return uint64_t(uintptr_t(bytes.data())); }
};

std::vector<const FakeCharacter*> g_fake_party;

uint64_t FakeRecordOfUnit(uint64_t unit) {
    for (const FakeCharacter* character : g_fake_party) {
        if (FakeCharacter::Address(character->unit) == unit) return FakeCharacter::Address(character->record);
    }
    return 0;
}

const char* g_test_campaign_title = nullptr;
const char* g_test_campaign_dir = nullptr;

unsigned TestCampaign(char* title, size_t title_size, char* dir, size_t dir_size) {
    if (!g_test_campaign_title) return 0;
    std::snprintf(title, title_size, "%s", g_test_campaign_title);
    std::snprintf(dir, dir_size, "%s", g_test_campaign_dir);
    return 1;
}

AppearanceInstance InstanceFor(const std::array<uint8_t, kCharIdentityBytes>& identity, int klass, int color, const char* entry,
                               const char* label) {
    AppearanceInstance instance{};
    std::memcpy(instance.identity, identity.data(), identity.size());
    instance.klass = uint8_t(klass);
    instance.color = uint8_t(color);
    std::snprintf(instance.entry, sizeof(instance.entry), "%s", entry);
    std::snprintf(instance.label, sizeof(instance.label), "%s", label);
    return instance;
}

uint64_t UnitAtlas(const FakeCharacter& character, uint64_t native) {
    GuestRegs regs{};
    regs.rax = FakeCharacter::Address(character.unit);
    regs.rdi = character.unit[0xcb];
    regs.rsi = character.unit[0xcc];
    appearance_unit_atlas(&regs);
    return regs.skip ? regs.rax : native;
}

void TestAppearanceHandlers() {
    const FakeCharacter vivian(1, 3, IdentityFor(0, 0x1d)), nicky(1, 3, IdentityFor(0, 0x1e)), zora(1, 3, IdentityFor(0, 0x1f));
    const FakeCharacter other_slot(1, 3, IdentityFor(1, 0x1d)); // the same serial in DATA 2
    g_fake_party = {&vivian, &nicky, &zora, &other_slot};
    appearance_hooks_set_record_of_unit(FakeRecordOfUnit);
    const AppearanceInstance served[] = {
        InstanceFor(IdentityFor(0, 0x1d), 1, 3, "PLAYER/AMAZON03_D1C01_AAAAAAAA.FTX", "DATA 1 slot 1 Amazon colour 3"),
        InstanceFor(IdentityFor(0, 0x1e), 1, 3, "PLAYER/AMAZON03_D1C02_BBBBBBBB.FTX", "DATA 1 slot 2 Amazon colour 3"),
    };
    const uint64_t native = 0x5151;

    appearance_hooks_set_instances(nullptr, 0);
    CHECK(UnitAtlas(vivian, native) == native); // no instances: every character native

    appearance_hooks_set_instances(served, 2);
    const uint64_t first = UnitAtlas(vivian, native), second = UnitAtlas(nicky, native);
    CHECK(first == uint64_t(uintptr_t(served[0].entry)) && second == uint64_t(uintptr_t(served[1].entry)));
    CHECK(UnitAtlas(vivian, native) == first);           // the same character gets the same instance again
    CHECK(UnitAtlas(zora, native) == native);            // same class and preset, no look: native
    CHECK(UnitAtlas(other_slot, native) == native);      // another DATA slot's character
    const auto highlighted = [](const FakeCharacter& character, int owner) {
        return dcp_highlight_look(0, FakeCharacter::Address(character.record), 1, 3, owner);
    };
    CHECK(highlighted(vivian, 0) == character_highlight_custom_key(served[0].entry) &&
          highlighted(nicky, 0) == character_highlight_custom_key(served[1].entry) && highlighted(vivian, 0) != highlighted(nicky, 0));
    CHECK(highlighted(zora, 0) == CHARACTER_HIGHLIGHT_NATIVE_LOOK && highlighted(other_slot, 0) == CHARACTER_HIGHLIGHT_NATIVE_LOOK);
    CHECK(highlighted(vivian, 1) == CHARACTER_HIGHLIGHT_NATIVE_LOOK); // another player's seat never wears a local look
    CHECK(appearance_instance_of_record(FakeCharacter::Address(vivian.record), 1, 2) == nullptr); // preset changed in game
    FakeCharacter changed = vivian;
    changed.record[APPEARANCE_RECORD_COLOR] = 2;
    changed.unit[0xcc] = 2;
    g_fake_party.push_back(&changed);
    CHECK(UnitAtlas(changed, native) == native);
    g_fake_party.pop_back();

    // Bytes 6 and 7 are not part of the identity the game compares.
    std::array<uint8_t, kCharIdentityBytes> loose = IdentityFor(0, 0x1d);
    loose[6] = 0x55;
    loose[7] = 0x66;
    CHECK(appearance_same_identity(loose.data(), served[0].identity));
    loose[12] = 0x44;
    CHECK(!appearance_same_identity(loose.data(), served[0].identity));

    // The Edit character preview reads the record itself.
    GuestRegs select{};
    select.rax = FakeCharacter::Address(nicky.record);
    select.rdi = 1;
    select.rsi = 3;
    appearance_select_atlas(&select);
    CHECK(select.skip == 1 && select.rax == uint64_t(uintptr_t(served[1].entry)));
    GuestRegs plain{};
    plain.rax = FakeCharacter::Address(zora.record);
    plain.rdi = 1;
    plain.rsi = 3;
    appearance_select_atlas(&plain);
    CHECK(plain.skip == 0 && plain.rax == FakeCharacter::Address(zora.record));

    // Effects copying a look: bound to their owner's instance, released by an explicit look, rebound on reuse.
    std::vector<uint8_t> effect(0x3900, 0);
    const uint64_t effect_address = FakeCharacter::Address(effect);
    const auto copy_look = [&](const FakeCharacter& owner) {
        GuestRegs regs{};
        regs.rdi = effect_address;
        regs.rsi = FakeCharacter::Address(owner.owner);
        appearance_effect_copy(&regs);
        const uint16_t klass = owner.unit[0xcb], color = owner.unit[0xcc];
        std::memcpy(effect.data() + 0x38e8, &klass, 2);
        std::memcpy(effect.data() + 0x38ea, &color, 2);
    };
    const auto effect_atlas = [&]() {
        GuestRegs regs{};
        regs.rdi = effect_address;
        regs.rax = native;
        appearance_effect_atlas(&regs);
        return regs.skip ? regs.rax : native;
    };
    copy_look(vivian);
    CHECK(effect_atlas() == uint64_t(uintptr_t(served[0].entry)));
    GuestRegs explicit_look{};
    explicit_look.rdi = effect_address;
    appearance_effect_set(&explicit_look);
    CHECK(effect_atlas() == native);
    copy_look(nicky);
    CHECK(effect_atlas() == uint64_t(uintptr_t(served[1].entry)));
    copy_look(zora);
    CHECK(effect_atlas() == native);
    copy_look(vivian);
    const uint16_t other_class = 0;
    std::memcpy(effect.data() + 0x38e8, &other_class, 2); // the descriptor was rewritten some other way
    CHECK(effect_atlas() == native);

    // A saved look is served only in the save container it was made for, so the same identity bytes in another
    // container keep their own character.
    AppearanceInstance scoped = served[0];
    std::snprintf(scoped.title_id, sizeof(scoped.title_id), "CUSA10454");
    std::snprintf(scoped.save_dir, sizeof(scoped.save_dir), "SAVEDATA00");
    appearance_hooks_set_campaign(TestCampaign);
    appearance_hooks_set_instances(&scoped, 1);
    g_test_campaign_title = "CUSA10454";
    g_test_campaign_dir = "SAVEDATA00";
    CHECK(UnitAtlas(vivian, native) == uint64_t(uintptr_t(scoped.entry)));
    g_test_campaign_title = "CUSA10209";
    g_test_campaign_dir = "SAVEDATA00";
    CHECK(UnitAtlas(vivian, native) == native);
    appearance_hooks_set_campaign(nullptr);
    g_test_campaign_title = nullptr;

    appearance_hooks_set_instances(nullptr, 0);
    copy_look(vivian);
    CHECK(effect_atlas() == native);
    appearance_hooks_set_record_of_unit(nullptr);
    g_fake_party.clear();
}

void TestWizardMenuPortraitSelection() {
    const FakeCharacter up(5, 0, IdentityFor(0, 3)), original(5, 0, IdentityFor(0, 4)), other(1, 0, IdentityFor(0, 5));
    g_fake_party = {&up, &original, &other};
    appearance_hooks_set_record_of_unit(FakeRecordOfUnit);
    auto raised = InstanceFor(IdentityFor(0, 3), 5, 0, "UP", "");
    raised.wizard_menu_portrait = 1;
    const AppearanceInstance saved[] = {raised, InstanceFor(IdentityFor(0, 4), 5, 0, "ORIGINAL", "")};
    appearance_hooks_set_instances(saved, 2);
    for (const FakeCharacter* character : g_fake_party) {
        for (const bool unit : {false, true}) {
            GuestRegs regs{};
            regs.rdi = character->record[APPEARANCE_RECORD_CLASS];
            regs.rax = FakeCharacter::Address(unit ? character->unit : character->record);
            if (unit) appearance_unit_menu_portrait(&regs);
            else appearance_record_menu_portrait(&regs);
            CHECK(bool(regs.skip) == (character == &up));
            if (regs.skip) CHECK(std::string_view(reinterpret_cast<const char*>(uintptr_t(regs.rax))) == APPEARANCE_WIZARD_MENU_ENTRY);
        }
    }
    appearance_hooks_set_instances(nullptr, 0);
    appearance_hooks_set_record_of_unit(nullptr);
    g_fake_party.clear();
}

// ---- the hooks installed and run: the atlas getters, the preview call and the effect paths as the game's code ----

#ifdef _WIN32
uint8_t* ExecutableMemory(size_t size) {
    return static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
}
#else
uint8_t* ExecutableMemory(size_t size) {
    void* memory = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return memory == MAP_FAILED ? nullptr : static_cast<uint8_t*>(memory);
}
#endif

void Put(uint8_t* at, std::initializer_list<uint8_t> bytes) {
    std::copy(bytes.begin(), bytes.end(), at);
}

void PutRel(uint8_t* image, size_t at, size_t target) {
    const int32_t rel = int32_t(int64_t(target) - int64_t(at + 5));
    std::memcpy(image + at + 1, &rel, 4);
}

std::vector<std::string> g_hook_notes;
void CaptureHookNote(const char* text) { g_hook_notes.emplace_back(text); }

constexpr const char* kCloneNote = "effect look clone sites unavailable; the Elf's arrows and phials stay native";
constexpr const char* kDoubleNote = "double sites unavailable; Teleport stays native";
constexpr const char* kThrownNote = "thrown weapon sites unavailable; weapons out of the hands stay native";
constexpr const char* kHeldNote = "held item preload site unavailable; its texture is loaded when thrown";

bool NotesAre(std::vector<std::string> expected) {
    std::sort(expected.begin(), expected.end());
    std::vector<std::string> got = g_hook_notes;
    std::sort(got.begin(), got.end());
    const bool same = got == expected;
    if (!same) {
        for (const std::string& note : got) std::printf("  hook note received: %s\n", note.c_str());
        for (const std::string& note : expected) std::printf("  hook note expected: %s\n", note.c_str());
    }
    g_hook_notes.clear();
    return same;
}

void TestAppearanceStubs() {
    enum : size_t { kAtlas = 0x100, kUnitOf = 0x180, kItemOf = 0x1c0, kGetterA = 0x200, kGetterB = 0x280, kSelect = 0x300,
                    kCopy = 0x400, kSet = 0x500, kName = 0x580, kWeaponName = 0x600, kShieldName = 0x640,
                    kWeaponGetters = 0x680, kNative = 0x800, kArmsDefault = 0x840, kArmsOther = 0x880, kShieldDefault = 0x8c0,
                    kShieldOther = 0x900, kWeaponPreview = 0x940, kShieldPreview = 0x9a0, kKindOneSet = 0xa00, kClone = 0xa40,
                    kCloneStride = 0x80, kCloneCall = 52, kDouble = 0xc40, kEquipmentCopy = 0xc90, kUnitInit = 0xca0,
                    kRecordOf = 0xcc0, kLostShot = 0xce0, kShotOwner = 0xd00, kActorOf = 0xd28, kDropRecord = 0xd30,
                    kUnitList = 0xd38, kLostDrop = 0xd40, kEntryOf = 0xd68, kDropLink = 0xd70, kPreload = 0xd90, kRecords = 0xe00,
                    kLostArms = 0xe40, kLostShield = 0xe70, kLostOther = 0xea0, kActorLoad = 0xed0, kActorRelease = 0xf10, kHeld = 0xf40,
                    kHeldShape = kHeld + 22, kGuard = 0xf90, kImage = 0x1000 };
    uint8_t* image = ExecutableMemory(0x4000);
    if (!image) {
        std::printf("no executable memory: appearance stub execution skipped\n");
        return;
    }
    std::memset(image, 0xcc, 0x4000);
    // atlas(class, preset): "NATIVE" for classes 0..5
    Put(image + kAtlas, {0x31, 0xc0, 0x89, 0xf9, 0x83, 0xff, 0x05, 0x77, 0x08, 0x48, 0x8d, 0x05, 0, 0, 0, 0, 0xc3, 0xc3});
    const int32_t native_rel = int32_t(kNative - (kAtlas + 16));
    std::memcpy(image + kAtlas + 12, &native_rel, 4);
    std::memcpy(image + kNative, "NATIVE", 7);
    Put(image + kUnitOf, {0x48, 0x8b, 0x87, 0xb8, 0x09, 0x00, 0x00, 0xc3});
    for (const size_t getter : {size_t(kGetterA), size_t(kGetterB)}) {
        Put(image + getter, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb, 0xe8, 0, 0, 0, 0, 0x44, 0x0f,
                             0xbe, 0xb0, 0xcb, 0x00, 0x00, 0x00, 0x48, 0x89, 0xdf, 0xe8, 0, 0, 0, 0, 0x0f, 0xb6, 0xb0,
                             0xcc, 0x00, 0x00, 0x00, 0x44, 0x89, 0xf7, 0x5b, 0x41, 0x5e, 0x5d, 0xe9, 0, 0, 0, 0});
        PutRel(image, getter + 10, kUnitOf);
        PutRel(image, getter + 26, kUnitOf);
        PutRel(image, getter + 45, kAtlas);
    }
    // preview(holder): push r12; push r14; mov r14,rdi; the game's record read and atlas call; rax = r12
    Put(image + kSelect - 7, {0x41, 0x54, 0x41, 0x56, 0x49, 0x89, 0xfe});
    Put(image + kSelect, {0x49, 0x8b, 0x86, 0xa8, 0x00, 0x00, 0x00, 0x45, 0x31, 0xe4, 0x48, 0x85, 0xc0, 0x74, 0x10, 0x0f,
                          0xbe, 0x78, 0x27, 0x0f, 0xb6, 0x70, 0x28, 0xe8, 0, 0, 0, 0, 0x49, 0x89, 0xc4,
                          0x4c, 0x89, 0xe0, 0x41, 0x5e, 0x41, 0x5c, 0xc3});
    PutRel(image, kSelect + 23, kAtlas);
    // copy(effect, owner), byte for byte the game's
    Put(image + kCopy, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x49, 0x89, 0xf6, 0x48, 0x89, 0xfb, 0x4d, 0x85, 0xf6, 0x74,
                        0x5b, 0x4c, 0x89, 0xf7, 0xe8, 0, 0, 0, 0, 0x48, 0x85, 0xc0, 0x74, 0x4e, 0x41, 0x0f, 0xb7, 0x8e, 0xe0,
                        0x39, 0x00, 0x00, 0x0f, 0xb6, 0x80, 0xcc, 0x00, 0x00, 0x00, 0xc6, 0x83, 0xe0, 0x38, 0x00, 0x00, 0x02,
                        0x66, 0x89, 0x8b, 0xe2, 0x38, 0x00, 0x00, 0x66, 0x89, 0x83, 0xe4, 0x38, 0x00, 0x00, 0xc6, 0x83, 0xe6,
                        0x38, 0x00, 0x00, 0x02, 0x66, 0x89, 0x8b, 0xe8, 0x38, 0x00, 0x00, 0x66, 0x89, 0x83, 0xea, 0x38, 0x00,
                        0x00, 0xc6, 0x83, 0xec, 0x38, 0x00, 0x00, 0x02, 0x66, 0x89, 0x8b, 0xee, 0x38, 0x00, 0x00, 0x66, 0x89,
                        0x83, 0xf0, 0x38, 0x00, 0x00, 0x5b, 0x41, 0x5e, 0x5d, 0xc3});
    PutRel(image, kCopy + 21, kUnitOf);
    Put(image + kSet, {0xc6, 0x87, 0xe6, 0x38, 0x00, 0x00, 0x02, 0x66, 0x89, 0xb7, 0xe8, 0x38, 0x00, 0x00, 0x66, 0x89, 0x97,
                       0xea, 0x38, 0x00, 0x00, 0xc3});
    Put(image + kName, {0x8b, 0xb7, 0xe8, 0x38, 0x00, 0x00, 0x0f, 0xbf, 0xfe, 0xc1, 0xfe, 0x10, 0xe9, 0, 0, 0, 0});
    PutRel(image, kName + 12, kAtlas);
    // Weapon and shield names (class, item): the default texture for item 1, another one for any other item.
    std::memcpy(image + kArmsDefault, "PLAYER/FIGHTER00_ARMS01.FTX", 28);
    std::memcpy(image + kArmsOther, "PLAYER/FIGHTER00_ARMS03.FTX", 28);
    std::memcpy(image + kShieldDefault, "PLAYER/FIGHTER00_SHIELD01.FTX", 30);
    std::memcpy(image + kShieldOther, "PLAYER/FIGHTER00_SHIELD03.FTX", 30);
    const auto put_lea = [&](size_t at, size_t text) {
        Put(image + at, {0x48, 0x8d, 0x05, 0, 0, 0, 0});
        const int32_t rel = int32_t(text - (at + 7));
        std::memcpy(image + at + 3, &rel, 4);
    };
    for (const auto& [function, fallback, other] : {std::tuple{size_t(kWeaponName), size_t(kArmsDefault), size_t(kArmsOther)},
                                                    std::tuple{size_t(kShieldName), size_t(kShieldDefault), size_t(kShieldOther)}}) {
        put_lea(function, fallback);
        Put(image + function + 7, {0x83, 0xfe, 0x01, 0x74, 0x07}); // cmp esi, 1; je ret
        put_lea(function + 12, other);
        Put(image + function + 19, {0xc3});
    }
    Put(image + kItemOf, {0x48, 0x89, 0xf8, 0xc3}); // the unit's equipped item is the unit block + 0x1e8
    const size_t weapon_getters[] = {kWeaponGetters, kWeaponGetters + 0x50, kWeaponGetters + 0xa0, kWeaponGetters + 0xf0};
    for (size_t g = 0; g < 4; ++g) {
        const size_t at = weapon_getters[g];
        Put(image + at, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb, 0xe8, 0, 0, 0, 0, 0x48, 0x85, 0xc0, 0x74, 0x39,
                         0x48, 0x05, 0xe8, 0x01, 0x00, 0x00, 0x48, 0x89, 0xc7, 0xe8, 0, 0, 0, 0, 0x48, 0x85, 0xc0, 0x74, 0x26, 0x44,
                         0x8b, 0x70, 0x40, 0x48, 0x89, 0xdf, 0x41, 0x81, 0xe6, 0xff, 0xff, 0xff, 0x01, 0xe8, 0, 0, 0, 0, 0x0f, 0xbe,
                         0xb8, 0xcb, 0x00, 0x00, 0x00, 0x44, 0x89, 0xf6, 0x5b, 0x41, 0x5e, 0x5d, 0xe9, 0, 0, 0, 0});
        PutRel(image, at + 10, kUnitOf);
        PutRel(image, at + 29, kItemOf);
        PutRel(image, at + 53, kUnitOf);
        PutRel(image, at + 72, g < 2 ? kWeaponName : kShieldName);
    }
    // preview(holder, item): push r14; mov r14,rdi; mov rax,rsi; the game's record read and name call; pop r14; ret
    for (const auto& [at, function] : {std::pair{size_t(kWeaponPreview), size_t(kWeaponName)}, std::pair{size_t(kShieldPreview), size_t(kShieldName)}}) {
        Put(image + at, {0x41, 0x56, 0x49, 0x89, 0xfe, 0x48, 0x89, 0xf0, 0x49, 0x8b, 0x8e, 0xa8, 0x00, 0x00, 0x00, 0xbe, 0xff,
                         0xff, 0xff, 0x01, 0x23, 0x70, 0x40, 0x0f, 0xbe, 0x79, 0x27, 0xe8, 0, 0, 0, 0, 0x41, 0x5e, 0xc3});
        PutRel(image, at + 27, function);
    }
    // clone(actor, effect, class, preset): an arrow's or phial's path, its explicit set call byte for byte the game's.
    Put(image + kKindOneSet, {0xc3});
    for (size_t c = 0; c < APPEARANCE_CLONE_HOOK_COUNT; ++c) {
        const size_t at = kClone + c * kCloneStride;
        Put(image + at, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x48, 0x83, 0xec, 0x48, 0x49, 0x89, 0xfc, 0x49,
                         0x89, 0xf6, 0x41, 0x89, 0xd5, 0x89, 0x4d, 0xbc, 0x41, 0x0f, 0xbf, 0x94, 0x24, 0xb8, 0x07, 0x00, 0x00, 0x4c,
                         0x89, 0xf7, 0xe8, 0, 0, 0, 0, 0x8b, 0x55, 0xbc, 0x4c, 0x89, 0xf7, 0x44, 0x89, 0xee, 0xe8, 0, 0, 0, 0,
                         0x48, 0x83, 0xc4, 0x48, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5d, 0xc3});
        PutRel(image, at + 38, kKindOneSet);
        PutRel(image, at + kCloneCall, kSet);
    }
    // double(caster, second actor): rax = the caster's unit, then the game's equipment copy between the two units
    Put(image + kDouble, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x49, 0x89, 0xf6, 0x48, 0x8b, 0x87, 0xb8, 0x09, 0x00, 0x00,
                          0x4c, 0x89, 0xf7, 0x48, 0x8d, 0x98, 0xe8, 0x01, 0x00, 0x00, 0xe8, 0, 0, 0, 0,
                          0x48, 0x8d, 0xb8, 0xe8, 0x01, 0x00, 0x00, 0x48, 0x89, 0xde, 0xe8, 0, 0, 0, 0,
                          0x5b, 0x41, 0x5e, 0x5d, 0xc3});
    PutRel(image, kDouble + 27, kUnitOf);
    PutRel(image, kDouble + 42, kEquipmentCopy);
    Put(image + kEquipmentCopy, {0x8b, 0x46, 0x40, 0x89, 0x47, 0x40, 0xc3});
    Put(image + kUnitInit, {0x53, 0x48, 0x89, 0xfb, 0xc7, 0x83, 0x70, 0x0a, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
                            0xc7, 0x83, 0x80, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5b, 0xc3});
    // Lost weapons: record(index) gives {model, texture}, 0 below zero; a shot's actor by its id among the unit's.
    Put(image + kRecordOf, {0x85, 0xff, 0x78, 0x12, 0x48, 0x63, 0xc7, 0x48, 0xc1, 0xe0, 0x04, 0x48, 0x8d, 0x0d, 0, 0, 0, 0,
                            0x48, 0x01, 0xc8, 0xc3, 0x31, 0xc0, 0xc3});
    const int32_t records_rel = int32_t(kRecords) - int32_t(kRecordOf + 18);
    std::memcpy(image + kRecordOf + 14, &records_rel, 4);
    Put(image + kLostShot, {0x55, 0x48, 0x89, 0xe5, 0x8b, 0xbf, 0x84, 0x3c, 0x00, 0x00, 0xe8, 0, 0, 0, 0, 0x48, 0x89, 0xc1, 0x31,
                            0xc0, 0x48, 0x85, 0xc9, 0x74, 0x04, 0x48, 0x8b, 0x41, 0x08, 0x5d, 0xc3});
    PutRel(image, kLostShot + 10, kRecordOf);
    Put(image + kShotOwner, {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89, 0xfb, 0xe8, 0, 0, 0, 0, 0x0f, 0xbf, 0xb3, 0x2c, 0x39,
                             0x00, 0x00, 0x48, 0x89, 0xc7, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x5d, 0xe9, 0, 0, 0, 0});
    PutRel(image, kShotOwner + 9, kUnitOf);
    PutRel(image, kShotOwner + 30, kActorOf);
    Put(image + kActorOf, {0x48, 0x8b, 0x44, 0xf7, 0x40, 0xc3});
    Put(image + kDropRecord, {0x8b, 0x3f, 0xe9, 0, 0, 0, 0});
    PutRel(image, kDropRecord + 2, kRecordOf);
    Put(image + kUnitList, {0x48, 0x8b, 0x47, 0x08, 0xc3});
    Put(image + kLostDrop, {0x55, 0x48, 0x89, 0xe5, 0x48, 0x81, 0xc7, 0x84, 0x29, 0x00, 0x00, 0xe8, 0, 0, 0, 0, 0x48, 0x89, 0xc1,
                            0x31, 0xc0, 0x48, 0x85, 0xc9, 0x74, 0x04, 0x48, 0x8b, 0x41, 0x08, 0x5d, 0xc3});
    PutRel(image, kLostDrop + 11, kDropRecord);
    Put(image + kEntryOf, {0x48, 0x8b, 0x04, 0xf7, 0xc3});
    Put(image + kDropLink, {0x48, 0x8b, 0x08, 0x48, 0x89, 0xc7, 0xff, 0x91, 0x70, 0x01, 0x00, 0x00, 0x8b, 0xb3, 0xd8, 0x29, 0x00,
                            0x00, 0x48, 0x89, 0xc7, 0xe8, 0, 0, 0, 0, 0x48, 0x85, 0xc0, 0xc3});
    PutRel(image, kDropLink + 21, kEntryOf);
    // preload(actor, names): the game's copy of the three names, then the stored texture name
    Put(image + kPreload, {0x55, 0x48, 0x89, 0xe5, 0x53, 0x48, 0x83, 0xec, 0x48, 0x48, 0x89, 0xfb, 0x48, 0x89, 0xf0,
                           0x48, 0x8b, 0x30, 0x48, 0x8b, 0x50, 0x08, 0x48, 0x8b, 0x48, 0x10, 0x48, 0x89, 0x75, 0xd0, 0x48, 0x89, 0x55,
                           0xc8, 0x48, 0x89, 0x4d, 0xc0, 0x48, 0x89, 0xdf, 0x48, 0x8b, 0x03, 0xff, 0x90, 0xb8, 0x0a, 0x00, 0x00,
                           0x48, 0x8b, 0x45, 0xc8, 0x48, 0x83, 0xc4, 0x48, 0x5b, 0x5d, 0xc3});
    std::memset(image + kRecords, 0, 0x40);
    for (const auto& [index, at, text] : {std::tuple{0, size_t(kLostArms), "player/fighter00_arms01_lost.ftx"},
                                          std::tuple{1, size_t(kLostShield), "player/fighter00_shield01_lost.ftx"},
                                          std::tuple{2, size_t(kLostOther), "player/fighter00_arms03_lost.ftx"}}) {
        std::memcpy(image + at, text, std::strlen(text) + 1);
        const uint64_t texture = uint64_t(uintptr_t(image + at));
        std::memcpy(image + kRecords + size_t(index) * 16 + 8, &texture, 8);
    }
    // load(actor): the game's prologue and first virtual call; release(actor); held(holder, names): the stored texture name
    Put(image + kActorLoad, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec,
                             0x28, 0x4c, 0x8b, 0x25, 0, 0, 0, 0, 0x49, 0x89, 0xfe, 0x49, 0x8b, 0x04, 0x24, 0x48,
                             0x89, 0x45, 0xd0, 0x49, 0x8b, 0x06, 0xff, 0x90, 0x78, 0x0a, 0x00, 0x00,
                             0x48, 0x83, 0xc4, 0x28, 0x5b, 0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3});
    const int32_t guard_rel = int32_t(kGuard) - int32_t(kActorLoad + 24);
    std::memcpy(image + kActorLoad + 20, &guard_rel, 4);
    const uint64_t guard[2] = {uint64_t(uintptr_t(image + kGuard + 8)), 0x5ac0ffee};
    std::memcpy(image + kGuard, guard, sizeof(guard));
    Put(image + kActorRelease, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x49, 0x89, 0xfe, 0x49, 0x83, 0xbe, 0xd0,
                                0x0a, 0x00, 0x00, 0x00, 0x74, 0x00, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3});
    Put(image + kHeld, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x50,
                        0x49, 0x89, 0xfd, 0x48, 0x89, 0xf0, 0x4c, 0x8b, 0x38, 0x4c, 0x8b, 0x70, 0x08, 0x48, 0x8b, 0x48, 0x10,
                        0x48, 0x89, 0x4d, 0xc0, 0x31, 0xc0, 0x4d, 0x8b, 0x65, 0x20, 0x48, 0x89, 0x45, 0xc8, 0x4d, 0x85, 0xe4,
                        0x4c, 0x89, 0xf0, 0x48, 0x83, 0xc4, 0x50, 0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5d, 0xc3});

    AppearanceSites sites{};
    g_hook_notes.clear();
    appearance_hooks_set_notes(CaptureHookNote);
    CHECK(appearance_hooks_locate(image, kImage, &sites) == 1);
    CHECK(sites.unit_atlas[0] == kGetterA + 45 && sites.unit_atlas[1] == kGetterB + 45 && sites.select_atlas == kSelect + 23);
    CHECK(sites.effect_copy == kCopy && sites.effect_set == kSet && sites.effect_atlas == kName);
    CHECK(sites.unit_weapon[0][0] == weapon_getters[0] + 72 && sites.unit_weapon[0][1] == weapon_getters[1] + 72);
    CHECK(sites.unit_weapon[1][0] == weapon_getters[2] + 72 && sites.unit_weapon[1][1] == weapon_getters[3] + 72);
    CHECK(sites.select_weapon[0] == kWeaponPreview + 27 && sites.select_weapon[1] == kShieldPreview + 27);
    CHECK(sites.weapon_name[0] == kWeaponName && sites.weapon_name[1] == kShieldName);
    for (size_t c = 0; c < APPEARANCE_CLONE_HOOK_COUNT; ++c) CHECK(sites.effect_clone[c] == kClone + c * kCloneStride + kCloneCall);
    CHECK(sites.double_equipment == kDouble + 42 && sites.unit_slot_init == kUnitInit + 4);
    CHECK(sites.lost_shot == kLostShot && sites.lost_drop == kLostDrop && sites.lost_preload == kPreload + 26);
    CHECK(sites.lost_shot_record == kRecordOf && sites.lost_shot_owner == kShotOwner && sites.lost_drop_record == kDropRecord &&
          sites.lost_drop_unit == kEntryOf);
    CHECK(sites.actor_load == kActorLoad && sites.actor_release == kActorRelease && sites.held_preload == kHeldShape + 11);

    // An executable whose arrow and phial sites are not exactly the three known ones keeps every one of them native, while the
    // rest of the Character Editor still installs: one site calling elsewhere, a fourth matching site, or no stub room
    // left for them (never some of the three).
    for (int variant = 0; variant < 3; ++variant) {
        std::vector<uint8_t> refused(image, image + 0x4000);
        size_t room = appearance_hooks_stub_bytes();
        if (variant == 2) {
            room = APPEARANCE_HOOK_COUNT * guest_hook_stub_size() + guest_hook_stub_size();
        } else if (variant == 0) {
            PutRel(refused.data(), kClone + kCloneStride + kCloneCall, kKindOneSet);
        } else {
            const size_t extra = size_t(kClone) + size_t(APPEARANCE_CLONE_HOOK_COUNT) * size_t(kCloneStride);
            CHECK(extra + kCloneStride <= kImage);
            std::memcpy(refused.data() + extra, refused.data() + kClone, kCloneStride);
            PutRel(refused.data(), extra + 38, kKindOneSet);
            PutRel(refused.data(), extra + kCloneCall, kSet);
        }
        AppearanceSites partial{};
        CHECK(appearance_hooks_locate(refused.data(), kImage, &partial) == 1);
        for (const uint64_t site : partial.effect_clone) CHECK(variant == 2 ? site != 0 : site == 0);
        CHECK(appearance_hooks_install(refused.data(), kImage, 0, &partial, refused.data() + 0x2000, room) == 1);
        CHECK(NotesAre(variant == 2 ? std::vector<std::string>{kCloneNote, kDoubleNote, kThrownNote, kHeldNote} : std::vector<std::string>{kCloneNote}));
        for (size_t c = 0; c < APPEARANCE_CLONE_HOOK_COUNT; ++c) CHECK(refused[kClone + c * kCloneStride + kCloneCall] == 0xe8);
        CHECK(refused[kSet] == 0xe9 && refused[kCopy] == 0xe9);
        appearance_hooks_set_weapon_names(nullptr, nullptr);
    }
    // The Teleport double and the lost weapons are found and installed whole or not at all, each without the other.
    for (const size_t broken : {size_t(kDouble + 20), size_t(kUnitInit + 4), size_t(kLostShot + 4), size_t(kShotOwner + 14),
                                size_t(kLostDrop + 4), size_t(kDropLink + 6), size_t(kPreload + 15), size_t(kActorLoad + 24),
                                size_t(kActorRelease + 10)}) {
        const bool twin = broken < kRecordOf;
        std::vector<uint8_t> refused(image, image + 0x4000);
        refused[broken] = 0x90;
        AppearanceSites partial{};
        CHECK(appearance_hooks_locate(refused.data(), kImage, &partial) == 1);
        CHECK((partial.double_equipment != 0) == !twin && (partial.unit_slot_init != 0) == !twin);
        CHECK((partial.lost_shot != 0) == twin && (partial.lost_drop != 0) == twin && (partial.lost_preload != 0) == twin);
        CHECK((partial.actor_load != 0) == twin && (partial.actor_release != 0) == twin && partial.held_preload != 0);
        CHECK(appearance_hooks_install(refused.data(), kImage, 0, &partial, refused.data() + 0x2000, appearance_hooks_stub_bytes()) == 1);
        CHECK(NotesAre({twin ? kDoubleNote : kThrownNote}));
        CHECK((refused[kDouble + 42] == 0xe8 && refused[kUnitInit + 4] != 0xe9) == twin);
        CHECK((refused[kLostShot] != 0xe9 && refused[kLostDrop] != 0xe9 && refused[kPreload + 26] != 0xe9) == !twin);
        CHECK((refused[kActorLoad] == 0x55 && refused[kActorRelease] == 0x55) == !twin && refused[kHeldShape + 11] == 0xe9);
        CHECK(refused[kClone + kCloneCall] == 0xe9 && refused[kSet] == 0xe9);
        appearance_hooks_set_weapon_names(nullptr, nullptr);
        appearance_hooks_set_lost_calls(nullptr);
    }
    // A signature found twice is ambiguous, one cut by the end of the image is incomplete: neither is guessed.
    const struct {
        size_t shape, site, length;
        uint64_t AppearanceSites::* found;
    } signatures[] = {
        {kDouble + 17, kDouble + 42, 30, &AppearanceSites::double_equipment}, {kUnitInit + 4, kUnitInit + 4, 20, &AppearanceSites::unit_slot_init},
        {kLostShot, kLostShot, 31, &AppearanceSites::lost_shot},              {kShotOwner, kLostShot, 35, &AppearanceSites::lost_shot},
        {kLostDrop, kLostDrop, 32, &AppearanceSites::lost_drop},              {kDropLink, kLostDrop, 29, &AppearanceSites::lost_drop},
        {kPreload + 15, kPreload + 26, 35, &AppearanceSites::lost_preload},   {kActorLoad, kActorLoad, 44, &AppearanceSites::actor_load},
        {kActorRelease, kActorRelease, 22, &AppearanceSites::actor_release},  {kHeldShape, kHeldShape + 11, 28, &AppearanceSites::held_preload},
    };
    for (const auto& signature : signatures) {
        for (const bool twice : {true, false}) {
            std::vector<uint8_t> refused(image, image + 0x4000);
            const size_t size = twice ? size_t(kImage) + 0x80 : signature.shape + signature.length - 1;
            if (twice) std::memcpy(refused.data() + kImage, refused.data() + signature.shape, signature.length);
            AppearanceSites partial{};
            CHECK(appearance_hooks_locate(refused.data(), size, &partial) == 1);
            CHECK(sites.*signature.found == signature.site && partial.*signature.found == 0);
            CHECK(appearance_hooks_install(refused.data(), size, 0, &partial, refused.data() + 0x2000, appearance_hooks_stub_bytes()) == 1);
            const char* group = signature.found == &AppearanceSites::held_preload ? kHeldNote
                                : signature.found == &AppearanceSites::double_equipment || signature.found == &AppearanceSites::unit_slot_init ? kDoubleNote
                                                                                                                                              : kThrownNote;
            if (twice) {
                CHECK(NotesAre({group}));
            } else { // the image ends inside the signature: the sites behind it are missing too, so only the group itself is asked for
                CHECK(std::find(g_hook_notes.begin(), g_hook_notes.end(), group) != g_hook_notes.end());
                g_hook_notes.clear();
            }
            CHECK(refused[signature.site] == image[signature.site] && refused[kSet] == 0xe9 && refused[kGetterA + 45] == 0xe9);
            appearance_hooks_set_weapon_names(nullptr, nullptr);
            appearance_hooks_set_lost_calls(nullptr);
        }
    }
    // Another executable, or one of the known ones with a main site changed: no site is given and nothing is written.
    for (const size_t broken : {size_t(0), size_t(kGetterA + 4), size_t(kSelect + 7), size_t(kCopy + 13), size_t(kSet + 7), size_t(kName + 6),
                                size_t(kWeaponPreview + 14), size_t(kArmsDefault + 7)}) {
        std::vector<uint8_t> foreign(image, image + 0x4000);
        if (broken) foreign[broken] ^= 0x5a;
        else std::fill(foreign.begin(), foreign.begin() + kImage, uint8_t(0x90));
        const std::vector<uint8_t> before = foreign;
        AppearanceSites none;
        std::memset(&none, 0xff, sizeof(none));
        CHECK(appearance_hooks_locate(foreign.data(), kImage, &none) == 0);
        const AppearanceSites zero{};
        CHECK(std::memcmp(&none, &zero, sizeof(none)) == 0);
        CHECK(appearance_hooks_install(foreign.data(), kImage, 0, &none, foreign.data() + 0x2000, appearance_hooks_stub_bytes()) == 0);
        CHECK(foreign == before && NotesAre({}));
    }

    using Getter = const char*(GUEST_HOOK_ABI*)(uint64_t owner);
    using Preview = const char*(GUEST_HOOK_ABI*)(uint64_t holder);
    using Copy = void(GUEST_HOOK_ABI*)(uint64_t effect, uint64_t owner);
    using Set = void(GUEST_HOOK_ABI*)(uint64_t effect, int klass, int color);
    using Name = const char*(GUEST_HOOK_ABI*)(uint64_t effect);
    const Getter getter_a = reinterpret_cast<Getter>(image + kGetterA), getter_b = reinterpret_cast<Getter>(image + kGetterB);
    const Preview preview = reinterpret_cast<Preview>(image + kSelect - 7);
    const Copy copy = reinterpret_cast<Copy>(image + kCopy);
    const Set set = reinterpret_cast<Set>(image + kSet);
    const Name name = reinterpret_cast<Name>(image + kName);
    using WeaponPreview = const char*(GUEST_HOOK_ABI*)(uint64_t holder, uint64_t item);
    const auto weapon = [&](size_t getter, uint64_t owner) { return std::string(reinterpret_cast<Getter>(image + getter)(owner)); };
    const WeaponPreview weapon_preview = reinterpret_cast<WeaponPreview>(image + kWeaponPreview);
    const WeaponPreview shield_preview = reinterpret_cast<WeaponPreview>(image + kShieldPreview);

    FakeCharacter vivian(1, 3, IdentityFor(0, 0x1d)), nicky(1, 3, IdentityFor(0, 0x1e)), zora(1, 3, IdentityFor(0, 0x1f));
    const auto equip = [](FakeCharacter& character, uint32_t item) { std::memcpy(character.unit.data() + 0x1e8 + 0x40, &item, 4); };
    for (FakeCharacter* character : {&vivian, &nicky, &zora}) equip(*character, 1);
    g_fake_party = {&vivian, &nicky, &zora};
    const auto owner = [](const FakeCharacter& c) { return FakeCharacter::Address(c.owner); };
    CHECK(std::string(getter_a(owner(vivian))) == "NATIVE"); // the code runs as the game's before any hook

    CHECK(weapon(weapon_getters[0], owner(vivian)) == "PLAYER/FIGHTER00_ARMS01.FTX");

    AppearanceInstance served[] = {
        InstanceFor(IdentityFor(0, 0x1d), 1, 3, "PLAYER/AMAZON03_D1C01_AAAAAAAA.FTX", "DATA 1 slot 1 Amazon colour 3"),
        InstanceFor(IdentityFor(0, 0x1e), 1, 3, "PLAYER/AMAZON03_D1C02_BBBBBBBB.FTX", "DATA 1 slot 2 Amazon colour 3"),
    };
    std::snprintf(served[0].weapons[0].native, sizeof(served[0].weapons[0].native), "PLAYER/FIGHTER00_ARMS01.FTX");
    std::snprintf(served[0].weapons[0].entry, sizeof(served[0].weapons[0].entry), "PLAYER/FIGHTER00_ARMS01_D1C01_AAAAAAAA.FTX");
    std::snprintf(served[0].weapons[1].native, sizeof(served[0].weapons[1].native), "PLAYER/FIGHTER00_SHIELD01.FTX");
    std::snprintf(served[0].weapons[1].entry, sizeof(served[0].weapons[1].entry), "PLAYER/FIGHTER00_SHIELD01_D1C01_AAAAAAAA.FTX");
    std::snprintf(served[1].weapons[1].native, sizeof(served[1].weapons[1].native), "PLAYER/FIGHTER00_SHIELD01.FTX");
    std::snprintf(served[1].weapons[1].entry, sizeof(served[1].weapons[1].entry), "PLAYER/FIGHTER00_SHIELD01_D1C02_BBBBBBBB.FTX");
    appearance_hooks_set_record_of_unit(FakeRecordOfUnit);
    appearance_hooks_set_instances(served, 2);
    CHECK(appearance_hooks_install(image, kImage, 0, &sites, image + 0x2000, appearance_hooks_stub_bytes()) == 1);
    CHECK(NotesAre({}));

    // Weapons: the character's own default texture only; another item, another character or no custom weapon stay native.
    CHECK(weapon(weapon_getters[0], owner(vivian)) == served[0].weapons[0].entry);
    CHECK(weapon(weapon_getters[1], owner(vivian)) == served[0].weapons[0].entry);
    CHECK(weapon(weapon_getters[2], owner(vivian)) == served[0].weapons[1].entry);
    CHECK(weapon(weapon_getters[3], owner(nicky)) == served[1].weapons[1].entry);
    CHECK(weapon(weapon_getters[0], owner(nicky)) == "PLAYER/FIGHTER00_ARMS01.FTX"); // the shield alone is custom
    CHECK(weapon(weapon_getters[0], owner(zora)) == "PLAYER/FIGHTER00_ARMS01.FTX");
    CHECK(weapon(weapon_getters[2], owner(zora)) == "PLAYER/FIGHTER00_SHIELD01.FTX");
    equip(vivian, 3);
    CHECK(weapon(weapon_getters[0], owner(vivian)) == "PLAYER/FIGHTER00_ARMS03.FTX"); // an equipped weapon keeps its look
    CHECK(weapon(weapon_getters[2], owner(vivian)) == "PLAYER/FIGHTER00_SHIELD03.FTX");
    equip(vivian, 1);
    std::vector<uint8_t> weapon_holder(0x100, 0);
    const uint64_t vivian_record = FakeCharacter::Address(vivian.record), zora_record = FakeCharacter::Address(zora.record);
    const uint64_t item = FakeCharacter::Address(vivian.unit) + 0x1e8;
    std::memcpy(weapon_holder.data() + 0xa8, &vivian_record, 8);
    CHECK(std::string(weapon_preview(FakeCharacter::Address(weapon_holder), item)) == served[0].weapons[0].entry);
    CHECK(std::string(shield_preview(FakeCharacter::Address(weapon_holder), item)) == served[0].weapons[1].entry);
    std::memcpy(weapon_holder.data() + 0xa8, &zora_record, 8);
    CHECK(std::string(weapon_preview(FakeCharacter::Address(weapon_holder), item)) == "PLAYER/FIGHTER00_ARMS01.FTX");

    CHECK(std::string(getter_a(owner(vivian))) == served[0].entry);
    CHECK(std::string(getter_b(owner(nicky))) == served[1].entry);
    CHECK(std::string(getter_a(owner(zora))) == "NATIVE");
    CHECK(std::string(getter_b(owner(vivian))) == served[0].entry);
    std::vector<uint8_t> holder(0x100, 0);
    const uint64_t record = FakeCharacter::Address(nicky.record);
    std::memcpy(holder.data() + 0xa8, &record, 8);
    CHECK(std::string(preview(FakeCharacter::Address(holder))) == served[1].entry);
    const uint64_t native_record = FakeCharacter::Address(zora.record);
    std::memcpy(holder.data() + 0xa8, &native_record, 8);
    CHECK(std::string(preview(FakeCharacter::Address(holder))) == "NATIVE");

    std::vector<uint8_t> effect(0x3900, 0);
    const uint64_t effect_address = FakeCharacter::Address(effect);
    copy(effect_address, owner(vivian));
    CHECK(effect[0x38e6] == 2 && effect[0x38e8] == 1 && effect[0x38ea] == 3); // the game's own copy still runs
    CHECK(std::string(name(effect_address)) == served[0].entry);
    set(effect_address, 1, 3);
    CHECK(std::string(name(effect_address)) == "NATIVE");
    copy(effect_address, owner(nicky));
    CHECK(std::string(name(effect_address)) == served[1].entry);
    copy(effect_address, owner(zora));
    CHECK(std::string(name(effect_address)) == "NATIVE");

    // Issue #107: an effect given its actor's own class and preset (an Elf's arrow) wears that character's look; the same
    // explicit set from any other caller, another character or another class stays native.
    using Clone = void(GUEST_HOOK_ABI*)(uint64_t actor, uint64_t effect, int klass, int color);
    for (size_t c = 0; c < APPEARANCE_CLONE_HOOK_COUNT; ++c) {
        const Clone clone = reinterpret_cast<Clone>(image + kClone + c * kCloneStride);
        std::fill(effect.begin(), effect.end(), uint8_t(0));
        clone(owner(vivian), effect_address, 1, 3);
        CHECK(effect[0x38e6] == 2 && effect[0x38e8] == 1 && effect[0x38ea] == 3);
        CHECK(std::string(name(effect_address)) == served[0].entry);
        clone(owner(nicky), effect_address, 1, 3);
        CHECK(std::string(name(effect_address)) == served[1].entry);
        set(effect_address, 1, 3);
        CHECK(std::string(name(effect_address)) == "NATIVE");
        clone(owner(zora), effect_address, 1, 3);
        CHECK(std::string(name(effect_address)) == "NATIVE");
        clone(owner(vivian), effect_address, 2, 3);
        CHECK(std::string(name(effect_address)) == "NATIVE");
        clone(owner(vivian), effect_address, 1, 3);
        copy(effect_address, owner(zora));
        CHECK(std::string(name(effect_address)) == "NATIVE");
    }

    // Two Wizards of one preset with different looks, a Sorceress, a plain Wizard.
    const FakeCharacter merlin(5, 2, IdentityFor(2, 0x21)), gandalf(5, 2, IdentityFor(2, 0x22)), circe(4, 0, IdentityFor(2, 0x23));
    const FakeCharacter plain_wizard(5, 2, IdentityFor(2, 0x24));
    g_fake_party = {&vivian, &nicky, &zora, &merlin, &gandalf, &circe, &plain_wizard};
    const AppearanceInstance casters[] = {
        InstanceFor(IdentityFor(2, 0x21), 5, 2, "PLAYER/WIZARD02_D3C01_CCCCCCCC.FTX", "DATA 3 slot 1 Wizard colour 2"),
        InstanceFor(IdentityFor(2, 0x22), 5, 2, "PLAYER/WIZARD02_D3C02_DDDDDDDD.FTX", "DATA 3 slot 2 Wizard colour 2"),
        InstanceFor(IdentityFor(2, 0x23), 4, 0, "PLAYER/SORCERESS00_D3C03_EEEEEEEE.FTX", "DATA 3 slot 3 Sorceress colour 0"),
    };
    appearance_hooks_set_instances(casters, 3);
    for (size_t c = 0; c < APPEARANCE_CLONE_HOOK_COUNT; ++c) {
        const Clone clone = reinterpret_cast<Clone>(image + kClone + c * kCloneStride);
        clone(owner(merlin), effect_address, 5, 2);
        CHECK(std::string(name(effect_address)) == casters[0].entry);
        clone(owner(gandalf), effect_address, 5, 2);
        CHECK(std::string(name(effect_address)) == casters[1].entry);
        clone(owner(circe), effect_address, 4, 0);
        CHECK(std::string(name(effect_address)) == casters[2].entry);
        clone(owner(plain_wizard), effect_address, 5, 2);
        CHECK(std::string(name(effect_address)) == "NATIVE");
        clone(owner(vivian), effect_address, 1, 3); // vivian's look is no longer served
        CHECK(std::string(name(effect_address)) == "NATIVE");
    }

    // Issue #107: the second actor Teleport draws has no seat and wears its caster's look until its unit is made again.
    using Double = void(GUEST_HOOK_ABI*)(uint64_t caster, uint64_t actor);
    using UnitInit = void(GUEST_HOOK_ABI*)(uint64_t unit);
    const Double teleport = reinterpret_cast<Double>(image + kDouble);
    const UnitInit unit_init = reinterpret_cast<UnitInit>(image + kUnitInit);
    FakeCharacter twin(5, 2, {}), other_twin(5, 2, {}), circe_twin(4, 0, {});
    CHECK(std::string(getter_a(owner(twin))) == "NATIVE");
    teleport(owner(merlin), owner(twin));
    teleport(owner(gandalf), owner(other_twin));
    teleport(owner(circe), owner(circe_twin));
    CHECK(std::string(getter_a(owner(twin))) == casters[0].entry && std::string(getter_b(owner(twin))) == casters[0].entry);
    CHECK(std::string(getter_a(owner(other_twin))) == casters[1].entry);
    CHECK(std::string(getter_a(owner(circe_twin))) == casters[2].entry);
    copy(effect_address, owner(twin)); // what the double leaves behind wears the caster's look too
    CHECK(std::string(name(effect_address)) == casters[0].entry);
    twin.unit[0xcc] = 1;
    CHECK(std::string(getter_a(owner(twin))) == "NATIVE"); // another preset than the caster's
    twin.unit[0xcc] = 2;
    unit_init(FakeCharacter::Address(twin.unit));
    int32_t slot = 0;
    std::memcpy(&slot, twin.unit.data() + 0xa70, 4);
    CHECK(slot == -1); // the game's own creation still runs
    CHECK(std::string(getter_a(owner(twin))) == "NATIVE" && std::string(getter_a(owner(other_twin))) == casters[1].entry);
    teleport(owner(plain_wizard), owner(other_twin));
    CHECK(std::string(getter_a(owner(other_twin))) == "NATIVE");
    for (FakeCharacter* made : {&twin, &other_twin, &circe_twin}) unit_init(FakeCharacter::Address(made->unit));

    // Issue #107: a weapon out of its owner's hands (thrown, on the ground, loaded ahead) keeps that owner's look; two
    // Fighters of one preset keep their own, and a plain one, an enemy and another item stay native.
    const FakeCharacter arthur(0, 2, IdentityFor(2, 0x31)), bors(0, 2, IdentityFor(2, 0x32)), plain_fighter(0, 2, IdentityFor(2, 0x33));
    const FakeCharacter enemy(0, 2, {}); // in no seat
    g_fake_party = {&arthur, &bors, &plain_fighter};
    AppearanceInstance throwers[] = {
        InstanceFor(IdentityFor(2, 0x31), 0, 2, "PLAYER/FIGHTER02_D3C01_AAAAAAAA.FTX", "DATA 3 slot 1 Fighter colour 2"),
        InstanceFor(IdentityFor(2, 0x32), 0, 2, "PLAYER/FIGHTER02_D3C02_BBBBBBBB.FTX", "DATA 3 slot 2 Fighter colour 2"),
    };
    const auto lose = [](AppearanceInstance& instance, int w, const char* native, const char* entry) {
        std::snprintf(instance.lost[w].native, sizeof(instance.lost[w].native), "%s", native);
        std::snprintf(instance.lost[w].entry, sizeof(instance.lost[w].entry), "%s", entry);
    };
    lose(throwers[0], 0, "PLAYER/FIGHTER00_ARMS01_LOST.FTX", "PLAYER/FIGHTER00_ARMS01_LOST_D3C01_AAAAAAAA.FTX");
    lose(throwers[0], 1, "PLAYER/FIGHTER00_SHIELD01_LOST.FTX", "PLAYER/FIGHTER00_SHIELD01_LOST_D3C01_AAAAAAAA.FTX");
    lose(throwers[1], 0, "PLAYER/FIGHTER00_ARMS01_LOST.FTX", "PLAYER/FIGHTER00_ARMS01_LOST_D3C02_BBBBBBBB.FTX");
    appearance_hooks_set_instances(throwers, 2);

    const FakeCharacter* const actors[] = {&arthur, &bors, &plain_fighter, &enemy};
    const auto put64 = [](std::vector<uint8_t>& block, size_t at, uint64_t value) { std::memcpy(block.data() + at, &value, 8); };
    const uint64_t code = uint64_t(uintptr_t(image));
    std::vector<uint8_t> unit_table(0x178, 0), units(0x60, 0), shot(0x3c90, 0), drop(0x2a00, 0), list(0x20, 0);
    std::vector<std::vector<uint8_t>> entries(4, std::vector<uint8_t>(0x1e8, 0)), links(4, std::vector<uint8_t>(0x98, 0));
    put64(unit_table, 0x170, code + kUnitList);
    put64(units, 0, FakeCharacter::Address(unit_table));
    put64(units, 8, FakeCharacter::Address(list));
    put64(shot, 0x9b8, FakeCharacter::Address(units));
    put64(drop, 0x9b8, FakeCharacter::Address(units));
    for (size_t a = 0; a < 4; ++a) {
        put64(units, 0x40 + a * 8, owner(*actors[a]));
        put64(entries[a], 0x1e0, owner(*actors[a]));
        put64(links[a], 0x90, FakeCharacter::Address(entries[a]));
        put64(list, a * 8, FakeCharacter::Address(links[a]));
    }
    // Every shot and dropped weapon is loaded anew; `thrown_name` and `dropped_name` ask the same object again.
    using Resources = void(GUEST_HOOK_ABI*)(uint64_t actor);
    const Resources load = reinterpret_cast<Resources>(image + kActorLoad), release = reinterpret_cast<Resources>(image + kActorRelease);
    std::vector<uint8_t> actor_table(0xac0, 0), names(0x18, 0);
    put64(actor_table, 0xab8, code + kKindOneSet);
    put64(actor_table, 0xa78, code + kKindOneSet);
    put64(shot, 0, FakeCharacter::Address(actor_table));
    put64(drop, 0, FakeCharacter::Address(actor_table));
    const auto asked = [&](size_t function, const std::vector<uint8_t>& object) -> std::string {
        const char* texture = reinterpret_cast<Getter>(image + function)(FakeCharacter::Address(object));
        return texture ? texture : "none";
    };
    const auto thrown = [&](int actor, int32_t index) -> std::string {
        const int16_t id = int16_t(actor);
        std::memcpy(shot.data() + 0x392c, &id, 2);
        std::memcpy(shot.data() + 0x3c84, &index, 4);
        load(FakeCharacter::Address(shot));
        const std::string texture = asked(kLostShot, shot);
        CHECK(asked(kLostShot, shot) == texture);
        return texture;
    };
    const auto dropped = [&](int32_t actor, int32_t index) -> std::string {
        std::memcpy(drop.data() + 0x29d8, &actor, 4);
        std::memcpy(drop.data() + 0x2984, &index, 4);
        load(FakeCharacter::Address(drop));
        const std::string texture = asked(kLostDrop, drop);
        CHECK(asked(kLostDrop, drop) == texture);
        return texture;
    };
    // The second item in the hand, through its holder.
    const auto held = [&](const FakeCharacter& character, size_t texture) {
        std::vector<uint8_t> holder(0x40, 0);
        put64(holder, 0x20, owner(character) + 0xa8);
        put64(names, 8, code + texture);
        using Held = const char*(GUEST_HOOK_ABI*)(uint64_t holder, uint64_t names);
        return std::string(reinterpret_cast<Held>(image + kHeld)(FakeCharacter::Address(holder), FakeCharacter::Address(names)));
    };
    const auto preloaded = [&](const FakeCharacter& character, size_t texture) {
        FakeCharacter loading = character;
        put64(loading.owner, 0, FakeCharacter::Address(actor_table));
        put64(names, 8, code + texture);
        using Preload = const char*(GUEST_HOOK_ABI*)(uint64_t actor, uint64_t names);
        return std::string(reinterpret_cast<Preload>(image + kPreload)(FakeCharacter::Address(loading.owner), FakeCharacter::Address(names)));
    };
    const std::string arms = "player/fighter00_arms01_lost.ftx", shield = "player/fighter00_shield01_lost.ftx";
    for (int round = 0; round < 2; ++round) { // thrown, recovered and thrown again
        CHECK(preloaded(arthur, kLostArms) == throwers[0].lost[0].entry && preloaded(bors, kLostArms) == throwers[1].lost[0].entry);
        CHECK(thrown(0, 0) == throwers[0].lost[0].entry && thrown(1, 0) == throwers[1].lost[0].entry);
        CHECK(dropped(0, 0) == throwers[0].lost[0].entry && dropped(1, 0) == throwers[1].lost[0].entry);
        // Equipped behind the other one and swapped in: loaded under the name it is thrown with.
        CHECK(held(arthur, kLostArms) == throwers[0].lost[0].entry && held(bors, kLostArms) == throwers[1].lost[0].entry);
        CHECK(held(arthur, kLostShield) == throwers[0].lost[1].entry && held(bors, kLostShield) == shield);
    }
    CHECK(held(plain_fighter, kLostArms) == arms && held(enemy, kLostArms) == arms);
    CHECK(held(arthur, kLostOther) == "player/fighter00_arms03_lost.ftx");
    CHECK(thrown(0, 1) == throwers[0].lost[1].entry && dropped(0, 1) == throwers[0].lost[1].entry);
    CHECK(thrown(1, 1) == shield && dropped(1, 1) == shield); // only the sword is custom
    CHECK(thrown(2, 0) == arms && dropped(2, 0) == arms && preloaded(plain_fighter, kLostArms) == arms);
    CHECK(thrown(3, 0) == arms && dropped(3, 0) == arms && preloaded(enemy, kLostArms) == arms);
    CHECK(thrown(0, 2) == "player/fighter00_arms03_lost.ftx" && dropped(0, 2) == "player/fighter00_arms03_lost.ftx");
    CHECK(preloaded(arthur, kLostOther) == "player/fighter00_arms03_lost.ftx");
    CHECK(thrown(0, -1) == "none" && dropped(0, -1) == "none");
    CHECK(dropped(-1, 0) == arms); // nobody's
    put64(list, 0, 0);
    CHECK(dropped(0, 0) == arms); // its owner left before it was made
    put64(list, 0, FakeCharacter::Address(links[0]));
    // A weapon on the ground keeps the name it was loaded with for as long as it exists, its owner gone or replaced by
    // another player; the next object at its address starts over.
    CHECK(dropped(0, 0) == throwers[0].lost[0].entry);
    put64(list, 0, 0);
    CHECK(asked(kLostDrop, drop) == throwers[0].lost[0].entry);
    put64(list, 0, FakeCharacter::Address(links[1]));
    CHECK(asked(kLostDrop, drop) == throwers[0].lost[0].entry);
    release(FakeCharacter::Address(drop));
    CHECK(asked(kLostDrop, drop) == throwers[1].lost[0].entry);
    put64(list, 0, FakeCharacter::Address(links[2]));
    CHECK(dropped(0, 0) == arms);
    put64(list, 0, FakeCharacter::Address(links[0]));
    lose(throwers[0], 0, "PLAYER/FIGHTER00_ARMS01_LOST.FTX", ""); // back to the native colours
    CHECK(thrown(0, 0) == arms && dropped(0, 0) == arms && preloaded(arthur, kLostArms) == arms &&
          held(arthur, kLostArms) == arms);
    CHECK(thrown(1, 0) == throwers[1].lost[0].entry);
    appearance_hooks_set_instances(nullptr, 0);
    CHECK(thrown(1, 0) == arms && dropped(1, 0) == arms && preloaded(bors, kLostArms) == arms);

    appearance_hooks_set_instances(served, 2);
    g_fake_party = {&vivian, &nicky, &zora};

    appearance_hooks_set_instances(nullptr, 0);
    CHECK(std::string(getter_a(owner(vivian))) == "NATIVE");
    CHECK(weapon(weapon_getters[0], owner(vivian)) == "PLAYER/FIGHTER00_ARMS01.FTX");
    appearance_hooks_set_record_of_unit(nullptr);
    appearance_hooks_set_weapon_names(nullptr, nullptr);
    appearance_hooks_set_lost_calls(nullptr);
    g_fake_party.clear();
    // A second install over the hooked sites finds no original bytes: nothing is written.
    CHECK(appearance_hooks_locate(image, kImage, &sites) == 0);
    appearance_hooks_set_notes(nullptr);
}

// ---- the local boot images: the six sites found once, on the atlas function, and installable ----

uint64_t ReadLe64At(std::ifstream& in) {
    uint8_t b[8] = {};
    in.read(reinterpret_cast<char*>(b), 8);
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = v << 8 | b[i];
    return v;
}

// The memory image inside build/image/<folder>/boot.bin (layout written by launcher/boot_image.cpp).
std::vector<uint8_t> BootImageAt(const fs::path& path, uint64_t* entry) {
    std::ifstream in(path, std::ios::binary);
    char magic[8] = {};
    if (!in || !in.read(magic, 8) || std::memcmp(magic, "DCPBOOT1", 8) != 0) return {};
    const uint64_t size = ReadLe64At(in);
    *entry = ReadLe64At(in);
    const uint64_t segments = ReadLe64At(in), relocs = ReadLe64At(in), names = ReadLe64At(in);
    ReadLe64At(in), ReadLe64At(in);
    for (int i = 0; i < 4; ++i) ReadLe64At(in);
    const uint64_t modules = ReadLe64At(in);
    in.seekg(std::streamoff(modules * 56), std::ios::cur);
    const uint64_t bindings = ReadLe64At(in);
    in.seekg(std::streamoff(bindings * 24 + segments * 24 + names * 128 + relocs * 32), std::ios::cur);
    std::vector<uint8_t> image(size);
    if (!in.read(reinterpret_cast<char*>(image.data()), std::streamsize(size))) return {};
    return image;
}

// The executable a boot image was made from, by the eboot SHA-256 its image.json records (never by folder name).
std::string ImageEbootSha256(const fs::path& folder) {
    std::ifstream in(folder / "image.json", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string field = "\"eboot_sha256\": \"";
    const size_t at = text.find(field);
    return at == std::string::npos || text.size() < at + field.size() + 64 ? std::string() : text.substr(at + field.size(), 64);
}

void TestAppearanceSites(const fs::path& source_dir) {
    struct Expected {
        const char* build;
        const char* eboot_sha256;
        uint64_t unit[2], select, copy, set, name;
        uint64_t weapon_unit[2][2], weapon_select[2], weapon_name[2];
        uint64_t clone[APPEARANCE_CLONE_HOOK_COUNT]; // these and the next, read from each executable's real image
        uint64_t double_equipment, unit_slot_init, lost_shot, lost_owner, lost_drop, lost_link, lost_preload, actor_load, actor_release, held_preload;
    };
    static const Expected kBuilds[] = {
        {"CUSA10454 1.00 USA", "f9bff150c4c28507096e7e143a07492063ed89bf05ac6cb995a55a0946e3508a",
         {0x10899d, 0x2dfc8d}, 0x39f511, 0x30e0b0, 0x30e150, 0x30de3e,
         {{0x1088f8, 0x2dfbe8}, {0x108958, 0x2dfc48}}, {0x39f49d, 0x39f4f2}, {0x251f0, 0x25330}, {0x1ae71b, 0x1ae7d9, 0x1ae969},
         0x3445f6, 0x2e9529, 0x31dd40, 0x30ed80, 0x1844b0, 0x184327, 0x2a0151, 0x285dc0, 0x2863b0, 0x14d605},
        {"CUSA10454 1.01 USA", "434b3bb43f407990f7b861ed57b8007ba459d63af25b1511ce7489be94c908c0",
         {0x10899d, 0x2dfc8d}, 0x39f511, 0x30e0b0, 0x30e150, 0x30de3e,
         {{0x1088f8, 0x2dfbe8}, {0x108958, 0x2dfc48}}, {0x39f49d, 0x39f4f2}, {0x251f0, 0x25330}, {0x1ae71b, 0x1ae7d9, 0x1ae969},
         0x3445f6, 0x2e9529, 0x31dd40, 0x30ed80, 0x1844b0, 0x184327, 0x2a0151, 0x285dc0, 0x2863b0, 0x14d605},
        {"CUSA07001 1.00 Japan", "e838e5c551f4ea2d13a13246dcd5474a888c56aa8abf5110f1219c0ceb0ae05f",
         {0x107f8d, 0x2df19d}, 0x39e991, 0x30d5c0, 0x30d660, 0x30d34e,
         {{0x107ee8, 0x2df0f8}, {0x107f48, 0x2df158}}, {0x39e91d, 0x39e972}, {0x24f30, 0x25070}, {0x1adcab, 0x1add69, 0x1adef9},
         0x343ae6, 0x2e8a39, 0x31d230, 0x30e270, 0x183a90, 0x183907, 0x29f681, 0x285330, 0x285920, 0x14cbe5},
        {"CUSA07001 1.02 Japan", "e512685aef4fa1e50eafec8c9699b611992356cbae84e9b0147febceb49843fe",
         {0x10826d, 0x2df56d}, 0x39edd1, 0x30d990, 0x30da30, 0x30d71e,
         {{0x1081c8, 0x2df4c8}, {0x108228, 0x2df528}}, {0x39ed5d, 0x39edb2}, {0x24f50, 0x25090}, {0x1adfeb, 0x1ae0a9, 0x1ae239},
         0x343ed6, 0x2e8e09, 0x31d620, 0x30e660, 0x183d80, 0x183bf7, 0x29fa21, 0x285690, 0x285c80, 0x14ced5},
        {"CUSA07001 1.03 Japan", "dccfd331b02d462f6586330664b230a887928ed1b3909f8625b49623630d1a64",
         {0x1082bd, 0x2df5bd}, 0x39ee21, 0x30d9e0, 0x30da80, 0x30d76e,
         {{0x108218, 0x2df518}, {0x108278, 0x2df578}}, {0x39edad, 0x39ee02}, {0x24f50, 0x25090}, {0x1ae03b, 0x1ae0f9, 0x1ae289},
         0x343f26, 0x2e8e59, 0x31d670, 0x30e6b0, 0x183dd0, 0x183c47, 0x29fa71, 0x2856e0, 0x285cd0, 0x14cf25},
        {"CUSA10209 1.00 Asia/Hong Kong", "d37cbc39d84524dd38b818a18bba26ec556bb13e075c493fc927163fec8d039b",
         {0x10811d, 0x2df32d}, 0x39eb01, 0x30d750, 0x30d7f0, 0x30d4de,
         {{0x108078, 0x2df288}, {0x1080d8, 0x2df2e8}}, {0x39ea8d, 0x39eae2}, {0x24e10, 0x24f50}, {0x1ade3b, 0x1adef9, 0x1ae089},
         0x343c76, 0x2e8bc9, 0x31d3c0, 0x30e400, 0x183c20, 0x183a97, 0x29f811, 0x2854c0, 0x285ab0, 0x14cd75},
    };
    std::vector<fs::path> folders;
    for (const fs::path& root : {source_dir / "build" / "image", source_dir / "build" / "research" / "image"}) {
        std::error_code ec;
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (fs::is_regular_file(it->path() / "boot.bin", ec)) folders.push_back(it->path());
        }
    }
    std::sort(folders.begin(), folders.end());
    int checked = 0;
    for (const fs::path& folder : folders) {
        const std::string sha256 = ImageEbootSha256(folder);
        const Expected* found = nullptr;
        for (const Expected& candidate : kBuilds) {
            if (sha256 == candidate.eboot_sha256) found = &candidate;
        }
        if (!found) {
            std::printf("boot image %s: eboot %s is not a pinned build, skipping\n", folder.filename().string().c_str(),
                        sha256.empty() ? "unknown" : sha256.c_str());
            continue;
        }
        const Expected& build = *found;
        uint64_t entry = 0;
        std::vector<uint8_t> image = BootImageAt(folder / "boot.bin", &entry);
        CHECK(!image.empty());
        if (image.empty()) continue;
        ++checked;
        std::printf("boot image %s is %s\n", folder.filename().string().c_str(), build.build);
        AppearanceSites sites{};
        CHECK(appearance_hooks_locate(image.data(), image.size(), &sites) == 1);
        CHECK(sites.unit_atlas[0] == build.unit[0] && sites.unit_atlas[1] == build.unit[1]);
        CHECK(sites.select_atlas == build.select && sites.effect_copy == build.copy && sites.effect_set == build.set &&
              sites.effect_atlas == build.name);
        for (int w = 0; w < APPEARANCE_WEAPON_COUNT; ++w) {
            CHECK(sites.unit_weapon[w][0] == build.weapon_unit[w][0] && sites.unit_weapon[w][1] == build.weapon_unit[w][1]);
            CHECK(sites.select_weapon[w] == build.weapon_select[w] && sites.weapon_name[w] == build.weapon_name[w]);
        }
        for (size_t c = 0; c < APPEARANCE_CLONE_HOOK_COUNT; ++c) {
            CHECK(sites.effect_clone[c] == build.clone[c]);
            CHECK(build.clone[c] + 5 <= image.size());
            if (build.clone[c] + 5 > image.size()) continue;
            int32_t rel = 0;
            std::memcpy(&rel, image.data() + build.clone[c] + 1, sizeof(rel));
            CHECK(image[build.clone[c]] == 0xe8 && int64_t(build.clone[c] + 5) + rel == int64_t(build.set));
        }
        CHECK(sites.double_equipment == build.double_equipment && sites.unit_slot_init == build.unit_slot_init);
        CHECK(sites.lost_shot == build.lost_shot && sites.lost_shot_owner == build.lost_owner && sites.lost_drop == build.lost_drop &&
              sites.lost_preload == build.lost_preload);
        CHECK(sites.actor_load == build.actor_load && sites.actor_release == build.actor_release && sites.held_preload == build.held_preload);
        for (const auto& [call, function] : {std::pair{build.lost_shot + 10, sites.lost_shot_record},
                                             std::pair{build.lost_drop + 11, sites.lost_drop_record},
                                             std::pair{build.lost_link + 21, sites.lost_drop_unit}}) {
            CHECK(call + 5 <= image.size());
            if (call + 5 > image.size()) continue;
            int32_t rel = 0;
            std::memcpy(&rel, image.data() + call + 1, sizeof(rel));
            CHECK(image[call] == 0xe8 && int64_t(call + 5) + rel == int64_t(function));
        }
        const size_t size = image.size(), room = appearance_hooks_stub_bytes();
        image.resize(size + 0x1000 + room);
        auto wizard = InstanceFor(IdentityFor(0, 3), 5, 0, "UP", "");
        wizard.wizard_menu_portrait = 1;
        appearance_hooks_set_instances(&wizard, 1);
        g_hook_notes.clear();
        appearance_hooks_set_notes(CaptureHookNote);
        CHECK(appearance_hooks_install(image.data(), size, entry, &sites, image.data() + size + 0x1000, room) == 1);
        appearance_hooks_set_notes(nullptr);
        CHECK(NotesAre({}));
        appearance_hooks_set_instances(nullptr, 0);
        for (const uint64_t site : sites.menu_portrait) CHECK(site > 0 && site < size && image[site] == 0xe9);
        for (const uint64_t site : {sites.unit_atlas[0], sites.unit_atlas[1], sites.select_atlas, sites.effect_copy,
                                    sites.effect_set, sites.effect_atlas, sites.unit_weapon[0][0], sites.unit_weapon[0][1],
                                    sites.unit_weapon[1][0], sites.unit_weapon[1][1], sites.select_weapon[0], sites.select_weapon[1],
                                    sites.effect_clone[0], sites.effect_clone[1], sites.effect_clone[2],
                                    sites.double_equipment, sites.unit_slot_init, sites.lost_shot, sites.lost_drop, sites.lost_preload,
                                    sites.actor_load, sites.actor_release, sites.held_preload}) {
            CHECK(image[site] == 0xe9);
        }
        appearance_hooks_set_weapon_names(nullptr, nullptr);
        appearance_hooks_set_lost_calls(nullptr);
    }
    std::printf("appearance sites checked on %d local boot images\n", checked);
}

// The installed USA archive: per-character atlases added in CRI's order, every original entry left where it was.
void TestRealCustomOverlay(const fs::path& base, const fs::path& source_dir) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    const fs::path archive_path = app0 / "DRACRO.CPK";
    std::error_code ec;
    if (!fs::is_regular_file(archive_path, ec)) {
        std::printf("installed game not present, skipping the per-character overlay check\n");
        return;
    }
    const fs::path user = base / "overlay_user";
    fs::remove_all(user);
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{1, 3}, {1, 3}, {1, 3}, {0, 3}}));
    CustomStore store(CustomStorePath(user));
    CustomLook blue = HairLook({30, 90, 230});
    blue.identity = IdentityFor(0, 0x1d);
    CustomLook red = HairLook({200, 0, 0});
    red.identity = IdentityFor(0, 0x1e);
    store.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon}, blue);
    store.Set({"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kAmazon}, red);
    CustomLook armor{true, 3, {}};
    armor.identity = IdentityFor(0, 0x20);
    armor.Edit("armor").color = Rgb{40, 160, 90};
    store.Set({"CUSA10454", "SAVEDATA00", 0, 3, CharacterClass::kFighter}, armor);
    std::vector<std::string> notes;
    const std::vector<CustomInstance> planned = PlanCustomInstances(store, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes);
    CHECK(planned.size() == 3);

    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = PrimedRegions(base / "region_cache", {CharacterClass::kAmazon, CharacterClass::kFighter});
    CharacterArt art(sources);
    CHECK(!BuildCustomOverlay(archive_path, {}, art, notes));
    const std::optional<CustomOverlay> built = BuildCustomOverlay(archive_path, planned, art, notes);
    CHECK(built && built->runtime.size() == 3);
    if (!built || built->runtime.size() != 3) return;
    const uint64_t length = fs::file_size(archive_path);
    CHECK(built->overlay.length > length);
    for (const auto& [offset, data] : built->overlay.patches) CHECK(offset == 16 || offset >= length); // nothing old rewritten

    CpkArchive original, served;
    CHECK(original.Open(archive_path) && OpenOverlaid(archive_path, built->overlay, served));
    CHECK(served.entries().size() == original.entries().size() + 3);
    size_t moved = 0;
    for (const CpkEntry& entry : original.entries()) {
        const CpkEntry* kept = served.Find(entry.path);
        moved += !kept || kept->offset != entry.offset || kept->size != entry.size || kept->id != entry.id;
    }
    CHECK(moved == 0);
    const auto cri_key = [](const CpkEntry& entry) {
        std::string upper = entry.path;
        for (char& c : upper) c = char(std::toupper(static_cast<unsigned char>(c)));
        return upper;
    };
    bool ordered = true;
    for (size_t i = 1; i < served.entries().size(); ++i) ordered &= cri_key(served.entries()[i - 1]) < cri_key(served.entries()[i]);
    CHECK(ordered);

    const std::vector<uint8_t> amazon = original.Read(*original.Find("PLAYER/AMAZON03.FTX"));
    std::set<uint64_t> contents;
    for (size_t i = 0; i < planned.size(); ++i) {
        const AppearanceInstance& runtime = built->runtime[i];
        CHECK(planned[i].entry == runtime.entry && std::memcmp(runtime.identity, planned[i].identity.data(), kCharIdentityBytes) == 0);
        CHECK(runtime.klass == uint8_t(planned[i].instance.klass) && runtime.color == 3);
        const CpkEntry* entry = served.Find(runtime.entry);
        CHECK(entry && entry->size == entry->extract_size && entry->id >= original.entries().size());
        if (!entry) continue;
        const std::vector<uint8_t> bytes = ReadOverlaid(archive_path, built->overlay, entry->offset, entry->size);
        const std::vector<RegionMap>* maps = art.Regions(planned[i].instance.klass);
        const std::vector<uint8_t> source = original.Read(*original.Find(NativeColorAtlas(planned[i].instance.klass, 3)));
        CHECK(maps && bytes == CustomizeAtlas(source, *maps, planned[i].instance.klass, planned[i].look));
        CHECK(ReadFtxSurface(bytes, 0).has_value());
        contents.insert(Fnv1a(bytes));
    }
    CHECK(contents.size() == 3 && !contents.count(Fnv1a(amazon))); // two Amazons of one preset, two different atlases
    const CpkEntry* native = served.Find("PLAYER/AMAZON03.FTX");
    CHECK(native && native->offset == original.Find("PLAYER/AMAZON03.FTX")->offset); // the third Amazon reads the native one

    std::string error;
    const std::vector<std::pair<std::string, std::vector<uint8_t>>> existing = {{"PLAYER/AMAZON03.FTX", {1, 2, 3}}};
    CHECK(!OverlayAddedEntries(archive_path, length, existing, &error) && !error.empty());
}

void TestCustomOverrideModel(const fs::path& base) {
    CustomLook look{true, 2, {}};
    CHECK(look.OverrideCount() == 0 && !look.active());
    look.SetPartHidden("armor", false); // choosing "Shown" on a part that was never changed is not an override
    CHECK(look.OverrideCount() == 0 && !look.active());
    look.Edit("armor"); // an empty entry is not an override either
    CHECK(look.OverrideCount() == 0 && !look.active());
    look.ResetOverrides();
    look.SetPartColor("armor", {10, 20, 30});
    CHECK(look.OverrideCount() == 1 && look.active());
    look.SetPartHidden("trim", true);
    CHECK(look.OverrideCount() == 2);
    look.SetPartHidden("trim", false);
    CHECK(look.OverrideCount() == 1 && !look.Find("trim")); // hidden then shown leaves nothing behind
    look.SetPartHidden("armor", true);
    look.SetPartHidden("armor", false);
    CHECK(look.Find("armor") && look.Find("armor")->color); // the colour override survives
    look.ResetPart("armor");
    CHECK(look.OverrideCount() == 0 && look.parts.empty() && !look.active());
    look.SetPartColor("armor", {1, 2, 3});
    look.SetPartColor("trim", {4, 5, 6});
    look.ResetOverrides();
    CHECK(look.parts.empty() && look.enabled && look.base == 2);

    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kFighter};
    CustomStore store(CustomStorePath(base / "override_model"));
    store.Set(key, CustomLook{true, 2, {}});
    CHECK(store.Get(key) && store.Get(key)->enabled && store.Get(key)->parts.empty());
    CustomStore reread(CustomStorePath(base / "override_model"));
    CHECK(reread.Parse(store.Serialize()) && reread.Get(key) && reread.Get(key)->OverrideCount() == 0);
    for (const std::string& line : DescribeCustomChanges(CustomStore(CustomStorePath(base)), store)) {
        CHECK(line.find("Custom part") == std::string::npos);
    }

    const fs::path user = base / "zero_override_user";
    fs::remove_all(user);
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{0, 2}, {1, 3}}));
    CustomStore zero(CustomStorePath(user));
    zero.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kFighter}, CustomLook{true, 2, {}});
    CustomLook empty_entry{true, 3, {}};
    empty_entry.identity = IdentityFor(0, 0x1e);
    empty_entry.Edit("hair");
    zero.Set({"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kAmazon}, empty_entry);
    std::vector<std::string> notes;
    CHECK(PlanCustomInstances(zero, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes).empty()); // no atlas is generated
    CustomLook one{true, 3, {}};
    one.identity = IdentityFor(0, 0x1e);
    one.SetPartColor("hair", {30, 90, 230});
    zero.Set({"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kAmazon}, one);
    CHECK(PlanCustomInstances(zero, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes).size() == 1);

#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t start = page.find("void EditorPage::DrawCustom(");
    const std::string custom = page.substr(start, page.find("\n}\n", start) - start);
    CHECK(custom.find("look.Edit(") == std::string::npos && custom.find("look.parts") == std::string::npos);
    CHECK(page.find("look.SetPartColor(") != std::string::npos && custom.find("look.ResetPart(") != std::string::npos);
    const size_t reset_start = page.find("void EditorPage::DrawResetCustom(");
    const std::string reset = page.substr(reset_start, page.find("\n}\n", reset_start) - reset_start);
    CHECK(reset.find("look.ResetOverrides()") != std::string::npos && custom.find("SetPartHidden(") != std::string::npos);
    size_t at = 0;
    while ((at = custom.find("selected_part_ =", at)) != std::string::npos) {
        CHECK(custom.substr(at, 90).find("SetLook") == std::string::npos); // choosing a part never writes the look
        at += 10;
    }
    CHECK(custom.find("PartAverage") != std::string::npos && custom.find("ColorEdit3") == std::string::npos);
    const size_t appearance_start = page.find("void EditorPage::DrawAppearance(");
    const std::string appearance = page.substr(appearance_start, page.find("\n}\n", appearance_start) - appearance_start);
    CHECK(appearance.find("if (look.active() && figure)") != std::string::npos);
    CHECK(appearance.find("FindCustomPart(character.klass, selected_part_) : nullptr") == std::string::npos); // no tint over the figure
#endif
}

void TestCustomBaseInvariant(const fs::path& base, const fs::path& source_dir, CharacterClass klass) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    std::error_code ec;
    if (!fs::is_regular_file(app0 / "DRACRO.CPK", ec)) {
        std::printf("installed game not present, skipping the Custom base-colour invariant\n");
        return;
    }
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = PrimedRegions(base / "region_cache", {klass});
    CharacterArt art(sources);
    CpkArchive cpk;
    CHECK(cpk.Open(app0 / "DRACRO.CPK"));
    size_t exact_previews = 0, exact_atlases = 0;
    {
        const std::vector<RegionMap>* maps = art.Regions(klass);
        CHECK(maps != nullptr);
        if (!maps) return;
        std::vector<std::vector<uint8_t>> packs;
        for (int color = 0; color < kNativeColorCount; ++color) packs.push_back(cpk.Read(*cpk.Find(AtlasName(klass, color))));
        const std::span<const BodySurface> bodies = BodySurfacesOf(klass);

        for (int color = 0; color < kNativeColorCount; ++color) {
            const SpriteImage* native = art.Preview(klass, color);
            CHECK(native != nullptr);
            if (!native) continue;
            CustomLook zero{true, uint8_t(color), {}};
            const SpriteImage* custom = art.CustomPreview(klass, color, zero);
            CHECK(custom && custom->rgba == native->rgba && Fnv1a(custom->rgba) == Fnv1a(native->rgba));
            exact_previews += custom && custom->rgba == native->rgba;
            exact_atlases += CustomizeAtlas(packs[size_t(color)], *maps, klass, zero) == packs[size_t(color)];
            zero.Edit(CustomPartsOf(klass).front().key); // an entry with no colour and no visibility change
            const SpriteImage* touched_nothing = art.CustomPreview(klass, color, zero);
            CHECK(touched_nothing && touched_nothing->rgba == native->rgba);
            CHECK(CustomizeAtlas(packs[size_t(color)], *maps, klass, zero) == packs[size_t(color)]);

            // The native average is information for the swatch and creates no override.
            for (const CustomPart& part : CustomPartsOf(klass)) {
                const CustomLook watched{true, uint8_t(color), {}};
                art.PartAverage(klass, color, part);
                CHECK(watched.OverrideCount() == 0 && art.CustomPreview(klass, color, watched)->rgba == native->rgba);
            }
        }

        // One explicit override: everything outside its region keeps the exact native texels.
        for (const CustomPart& part : CustomPartsOf(klass)) {
            if (part.weapon >= 0) continue; // a weapon is its own texture, checked with the weapons
            for (const int color : {0, 1}) {
                CustomLook look{true, uint8_t(color), {}};
                look.SetPartColor(part.key, {30, 90, 230});
                CustomLook hidden{true, uint8_t(color), {}};
                hidden.SetPartHidden(part.key, true);
                size_t inside = 0, inside_changed = 0, outside_changed = 0, alpha_changed = 0, hidden_alpha_wrong = 0;
                for (size_t b = 0; b < bodies.size() && b < maps->size(); ++b) {
                    const std::optional<FtxSurface> source = ReadFtxSurface(packs[size_t(color)], bodies[b].surface);
                    CHECK(source.has_value());
                    if (!source) continue;
                    const RegionMap& map = (*maps)[b];
                    const LookShader shader(klass, look, map, [&](int x, int y) { return source->Texel(x, y); });
                    const LookShader hider(klass, hidden, map, [&](int x, int y) { return source->Texel(x, y); });
                    const uint16_t piece_bit = PieceBitOf(klass, part);
                    for (int y = 0; y < map.height; ++y) {
                        for (int x = 0; x < map.width; ++x) {
                            const uint8_t region = map.At(x, y);
                            const std::array<uint8_t, 4> native = source->Texel(x, y);
                            std::array<uint8_t, 4> after = native, gone = native;
                            shader.ApplyAt(x, y, after);
                            hider.ApplyAt(x, y, gone);
                            // A texel a piece part owns follows that part; the rest follow their region.
                            const uint16_t owned = map.Pieces(x, y) ;
                            const bool in_part = owned ? (piece_bit && (owned & piece_bit))
                                                       : (region && (part.regions >> (region - 1) & 1));
                            const bool helmet_sprite = InFighterHelmetSprite(klass, part.key, x, y);
                            if (!in_part) {
                                outside_changed += after != native || (!helmet_sprite && gone != native);
                                continue;
                            }
                            inside += native[3] > 0;
                            inside_changed += native[3] > 0 && after != native;
                            alpha_changed += after[3] != native[3];
                            // Hidden: its own texels cleared, nothing filled in; a part over a head or painted on the body shows it.
                            const bool underlaid = !part.bare_underlay.empty() || (!part.baked_underlay.empty() && (owned & kBakedPiece));
                            if (!helmet_sprite) hidden_alpha_wrong += underlaid ? gone[3] != native[3] : gone[3] != 0;
                        }
                    }
                }
                CHECK(outside_changed == 0 && alpha_changed == 0 && hidden_alpha_wrong == 0);
                CHECK(inside > 0 && inside_changed * 2 >= inside);

                // The runtime atlas differs from native only because of the override; Reset Part returns the native bytes.
                const std::optional<std::vector<uint8_t>> served = CustomizeAtlas(packs[size_t(color)], *maps, klass, look);
                CHECK(served && *served != packs[size_t(color)]);
                look.ResetPart(part.key);
                CHECK(!look.active() && CustomizeAtlas(packs[size_t(color)], *maps, klass, look) == packs[size_t(color)]);
                CHECK(art.CustomPreview(klass, color, look)->rgba == art.Preview(klass, color)->rgba);
            }
        }

        // Base switch: the override moves onto the new base and only its region differs from that preset.
        const CustomPart& first = CustomPartsOf(klass).front();
        for (int color = 1; color < kNativeColorCount; ++color) {
            CustomLook look{true, uint8_t(color), {}};
            look.SetPartColor(first.key, {30, 90, 230});
            for (size_t b = 0; b < bodies.size() && b < maps->size(); ++b) {
                const std::optional<FtxSurface> source = ReadFtxSurface(packs[size_t(color)], bodies[b].surface);
                if (!source) continue;
                const RegionMap& map = (*maps)[b];
                const LookShader shader(klass, look, map, [&](int x, int y) { return source->Texel(x, y); });
                size_t outside_changed = 0, region_changed = 0;
                for (int y = 0; y < map.height; ++y) {
                    for (int x = 0; x < map.width; ++x) {
                        std::array<uint8_t, 4> texel = source->Texel(x, y);
                        const std::array<uint8_t, 4> native = texel;
                        shader.ApplyAt(x, y, texel);
                        (shader.ChangesAt(x, y) ? region_changed : outside_changed) += texel != native;
                    }
                }
                CHECK(outside_changed == 0);
                CHECK(b > 0 || region_changed > 0);
            }
        }
    }
    CHECK(exact_previews == size_t(kNativeColorCount) && exact_atlases == size_t(kNativeColorCount));
    std::printf("%s: custom zero-override equals native: %zu/%d previews, %zu/%d atlases\n", std::string(ClassName(klass)).c_str(), exact_previews,
                kNativeColorCount, exact_atlases, kNativeColorCount);
}

void TestColorPickerModel() {
    CHECK(kPickerWidth >= 380.0f && kPickerWidth <= 420.0f && kPickerHeight <= 480.0f);
    const PickerPoint size{kPickerWidth, kPickerHeight};
    const PickerPoint view_min{0, 0}, view_max{1280, 800};
    // Room on the right of the swatch: it opens there.
    PickerPoint at = PlacePicker({300, 200}, {372, 234}, size, view_min, view_max, 250.0f, 12.0f);
    CHECK(at.x == 384.0f && at.y == 200.0f);
    // The swatch sits at the right edge of the page: the picker is clamped against the view, clear of the preview.
    at = PlacePicker({1100, 200}, {1172, 234}, size, view_min, view_max, 560.0f, 12.0f);
    CHECK(at.x == view_max.x - size.x && at.x >= 560.0f && at.x + size.x <= view_max.x);
    // Too low: moved up so that it stays inside the view.
    at = PlacePicker({1100, 700}, {1172, 734}, size, view_min, view_max, 560.0f, 12.0f);
    CHECK(at.y + size.y <= view_max.y && at.y >= view_min.y);
    // A narrow view keeps it inside even when the preview cannot be kept clear.
    at = PlacePicker({500, 100}, {560, 134}, size, view_min, {620, 800}, 400.0f, 12.0f);
    CHECK(at.x >= 0.0f && at.x + size.x <= 620.0f + 0.01f);
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
        const PickerPoint scaled{kPickerWidth * scale, kPickerHeight * scale};
        const PickerPoint place = PlacePicker({1500 * scale, 300}, {1580 * scale, 334}, scaled, {0, 0}, {1920 * scale, 1080 * scale},
                                              700 * scale, 12 * scale);
        CHECK(place.x >= 700 * scale && place.x + scaled.x <= 1920 * scale + 0.01f);
    }

    using O = PickerOutcome;
    CHECK(ResolvePicker(true, false, false, false, false) == O::kOpen);
    CHECK(ResolvePicker(true, true, false, false, false) == O::kCommit);   // OK
    CHECK(ResolvePicker(true, false, false, true, false) == O::kCommit);   // Enter
    CHECK(ResolvePicker(false, false, false, false, false) == O::kCommit); // a click outside
    CHECK(ResolvePicker(true, false, true, false, false) == O::kCancel);   // Cancel
    CHECK(ResolvePicker(false, false, false, false, true) == O::kCancel);  // Escape closes the popup first
    CHECK(ResolvePicker(true, false, false, false, true) == O::kCancel);

    // Cancel puts back exactly what the character had, so the dirty state returns with it.
    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kFighter};
    CustomStore saved(CustomStorePath("picker_saved")), working(CustomStorePath("picker_working"));
    CustomLook native_custom{true, 2, {}};
    saved.Set(key, native_custom);
    working = saved;
    CHECK(working == saved);
    std::optional<CustomLook> before = working.Get(key); // snapshot when the picker opens
    CustomLook live = *before;
    live.SetPartColor("armor", {200, 30, 30}); // live preview while choosing
    working.Set(key, live);
    CHECK(!(working == saved));
    live = *before; // Cancel from no override: no override comes back, not the displayed native average
    working.Set(key, live);
    CHECK(working == saved && working.Get(key)->OverrideCount() == 0);

    CustomLook with_override = native_custom;
    with_override.SetPartColor("armor", {10, 20, 30});
    with_override.SetPartHidden("trim", true);
    saved.Set(key, with_override);
    working = saved;
    before = working.Get(key);
    live = *before;
    live.SetPartColor("armor", {250, 250, 0});
    working.Set(key, live);
    CHECK(!(working == saved));
    working.Set(key, *before); // Cancel from an existing override restores it exactly, hidden trim included
    CHECK(working == saved && working.Get(key)->Find("armor")->color == (Rgb{10, 20, 30}) && working.Get(key)->Find("trim")->hidden);
    live.SetPartColor("armor", {250, 250, 0}); // OK keeps the live colour
    working.Set(key, live);
    CHECK(working.Get(key)->Find("armor")->color == (Rgb{250, 250, 0}) && !(working == saved));

#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t start = page.find("void EditorPage::DrawColorPicker(");
    const std::string picker = page.substr(start, page.find("\n}\n", start) - start);
    CHECK(picker.find("PlacePicker(") != std::string::npos && picker.find("kPickerWidth * scale") != std::string::npos);
    CHECK(picker.find("ui.AccentButton(Tr(\"OK\")") != std::string::npos && picker.find("ImGui::Button(Tr(\"Cancel\")") != std::string::npos);
    CHECK(picker.find("ImGuiKey_Enter") != std::string::npos && picker.find("ImGuiKey_Escape") != std::string::npos);
    CHECK(picker.find("ColorPicker4(") != std::string::npos && picker.find("pick_.original") != std::string::npos);
    CHECK(picker.find("ImGuiColorEditFlags_DisplayRGB") != std::string::npos && picker.find("ImGuiColorEditFlags_DisplayHSV") != std::string::npos &&
          picker.find("ImGuiColorEditFlags_DisplayHex") != std::string::npos && picker.find("ImGuiColorEditFlags_PickerHueBar") != std::string::npos);
    CHECK(picker.find("ResolvePicker(") != std::string::npos && picker.find("RestoreLook(pick_.before);") != std::string::npos);
    CHECK(page.find("ColorEdit3(") == std::string::npos);
    CHECK(page.find("pick_.before = OwnLook();") != std::string::npos);
    // Opening the picker or choosing a colour never touches the base colour.
    CHECK(picker.find("SetColor(") == std::string::npos && picker.find("look.base =") == std::string::npos);
#endif
}

void TestEditorNavigationModel() {
    CharacterNav nav;
    CHECK(!nav.editing() && !nav.appearance() && nav.open() == -1);
    CHECK(!nav.RequestAppearance() && !nav.loading()); // nothing to open without a character
    CHECK(!nav.appearance());
    nav.Open(3);
    CHECK(nav.editing() && !nav.appearance() && !nav.loading() && nav.open() == 3);
    CHECK(nav.RequestAppearance());
    CHECK(nav.editing() && nav.loading() && !nav.appearance() && nav.open() == 3); // the character stays fixed
    CHECK(!nav.RequestAppearance() && nav.loading());                           // no second load
    nav.FinishAppearance(true);
    CHECK(nav.editing() && nav.appearance() && !nav.loading() && nav.open() == 3);
    CHECK(!nav.RequestAppearance() && nav.appearance());
    nav.BackToCharacter();
    CHECK(nav.editing() && !nav.appearance() && nav.open() == 3); // the same character
    CHECK(nav.RequestAppearance());
    nav.FinishAppearance(false); // a failed load returns to the same Character Editor
    CHECK(nav.editing() && !nav.appearance() && !nav.loading() && nav.open() == 3);
    nav.FinishAppearance(true); // a late result without a request opens nothing
    CHECK(!nav.appearance());
    CHECK(nav.RequestAppearance());
    nav.Back();
    CHECK(!nav.editing() && !nav.appearance() && !nav.loading());
    nav.Open(1);
    CHECK(!nav.appearance() && !nav.loading()); // a character opens on its editor, not on a stale appearance view

#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const std::string header = ReadSource("launcher/editor_page.h");
    CHECK(header.find("Section") == std::string::npos && page.find("Section::") == std::string::npos);
    CHECK(page.find("{Tr(\"Character\"), Tr(\"Save Data\")}") == std::string::npos);
    const size_t draw_character = page.find("void EditorPage::DrawCharacter(");
    const std::string flow = page.substr(draw_character, page.find("\n}\n", draw_character) - draw_character);
    CHECK(flow.find("if (nav_.loading())") < flow.find("if (nav_.appearance())"));
    CHECK(flow.find("if (nav_.appearance())") < flow.find("if (nav_.editing())") && flow.find("DrawAppearance(ui)") < flow.find("DrawCharacterEditor(ui)"));
    CHECK(flow.find("DrawCharacterList(ui)") != std::string::npos && flow.find("DrawAppearanceLoading(ui)") != std::string::npos);
    const size_t editor_start = page.find("void EditorPage::DrawCharacterEditor(");
    const std::string editor = page.substr(editor_start, page.find("\n}\n", editor_start) - editor_start);
    CHECK(editor.find("TitleWithButton(ui, Tr(\"Character Editor\"), Tr(\"Back to Characters\"), ButtonIcon::kBack)") != std::string::npos);
    CHECK(editor.find("Tr(\"Appearance\")") == std::string::npos && editor.find("RequestAppearance()") != std::string::npos);
    const size_t appearance_start = page.find("void EditorPage::DrawAppearance(");
    const std::string view = page.substr(appearance_start, page.find("\n}\n", appearance_start) - appearance_start);
    CHECK(view.find("TitleWithButton(ui, Tr(\"Appearance\"), Tr(\"Back to Character Editor\"), ButtonIcon::kBack)") != std::string::npos);
    CHECK(view.find("nav_.BackToCharacter();") != std::string::npos && view.find("SetLook(") == std::string::npos);
    CHECK(view.find("nav_.BackToCharacter()") != std::string::npos && view.find("nav_.Back()") == std::string::npos);
    // Navigating writes nothing and discards nothing.
    for (const std::string& body : {editor, flow}) {
        CHECK(body.find("ApplyChanges") == std::string::npos && body.find("DiscardChanges") == std::string::npos &&
              Count(body, "->Save()") == 0 && Count(body, ".Save()") == 0);
    }
    CHECK(view.find("ApplyChanges") == std::string::npos && view.find("DiscardChanges") == std::string::npos &&
          Count(view, "->Save()") == 0 && Count(view, ".Save()") == 0);
    CHECK(Count(page, "DrawChanges(ui);") == 1 && Count(page, "Segmented(\"##editor_section\"") == 0 && Count(page, "ImGui::BeginChild(") == 1);
    // The character list names the chosen DATA slot, in both languages, and only in its title.
    CHECK(CharacterListTitle("Characters", 0) == "Characters (DATA 1)" && CharacterListTitle("Characters", 2) == "Characters (DATA 3)");
    CHECK(CharacterListTitle("Personagens", 1) == "Personagens (DATA 2)");
    CHECK(ReadSource("launcher/localization/pt_br_ui_text.cpp").find("\nCharacters\tPersonagens\n") != std::string::npos);
    const size_t list_start = page.find("void EditorPage::DrawCharacterList(");
    const std::string list = page.substr(list_start, page.find("\n}\n", list_start) - list_start);
    CHECK(list.find("ui.Heading(CharacterListTitle(Tr(\"Characters\"), selected_slot_).c_str());") != std::string::npos);
    const std::string slot_choice = FunctionBody(page, "void EditorPage::DrawSaveData(");
    CHECK(slot_choice.find("DataSlotChoiceLabel(model, selected_slot_, one, many)") != std::string::npos);
    CHECK(slot_choice.find("for (int slot = 0; slot < static_cast<int>(kDataSlotCount); ++slot)") != std::string::npos);
    CHECK(slot_choice.find("Tr(\"Gold\")") == std::string::npos && slot_choice.find("SelectSlot(slot, ui)") != std::string::npos);
    CHECK(slot_choice.find("Tr(\"character\")") != std::string::npos && slot_choice.find("Tr(\"characters\")") != std::string::npos);
    CHECK(list.find("DataSlotName(") == std::string::npos && Count(page, "CharacterListTitle(") == 1);
#endif
}

void TestFeather(const fs::path& base, const fs::path& source_dir) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    std::error_code ec;
    if (!fs::is_regular_file(app0 / "DRACRO.CPK", ec)) {
        std::printf("installed game not present, skipping the feather check\n");
        return;
    }
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = PrimedRegions(base / "region_cache", {CharacterClass::kAmazon});
    CharacterArt art(sources);
    CpkArchive cpk;
    CHECK(cpk.Open(app0 / "DRACRO.CPK"));
    const CustomPart* feather = FindCustomPart(CharacterClass::kAmazon, "feather");
    CHECK(feather != nullptr && !feather->pieces.empty() && PieceBitOf(CharacterClass::kAmazon, *feather) != 0);
    if (!feather) return;
    const std::vector<RegionMap>* maps = art.Regions(CharacterClass::kAmazon);
    CHECK(maps != nullptr);
    if (!maps) return;
    const std::optional<Mbs> select = ParseMbs(cpk.Read(*cpk.Find("PLAYER/AMAZON00_SELECT.MBS")));
    CHECK(select.has_value());
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(CharacterClass::kAmazon, color);
        size_t feather_pixels = 0;
        for (int y = 0; y < native.height; ++y) {
            for (int x = 0; x < native.width; ++x) feather_pixels += art.PartAt(CharacterClass::kAmazon, native, x, y) == feather;
        }
        CHECK(feather_pixels >= 150); // the feather is really there in the rendered Amazon
        CustomLook look{true, uint8_t(color), {}};
        look.SetPartColor("feather", {40, 120, 255});
        const SpriteImage changed = *art.CustomPreview(CharacterClass::kAmazon, color, look);
        size_t differing = 0, on_feather = 0, elsewhere = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            int delta = 0;
            for (int c = 0; c < 4; ++c) delta = std::max(delta, std::abs(int(native.rgba[p * 4 + c]) - int(changed.rgba[p * 4 + c])));
            if (delta <= 1) continue;
            ++differing;
            if (native.layer[p] != kNoLayer && select->layers[native.layer[p]].id == 362) ++on_feather;
            else ++elsewhere;
        }
        CHECK(differing >= 100 && on_feather >= elsewhere * 6); // the feather changes; at most filtered edges around it
        look.ResetPart("feather");
        CHECK(art.CustomPreview(CharacterClass::kAmazon, color, look)->rgba == native.rgba); // exact native pixels again
    }
}

// What the removed Headgear switch used to hide, as the parts that now hold it.
void SetHeadgear(CharacterClass klass, CustomLook& look, bool hidden) {
    for (const char* key : {"helmet", "feather", "hood", "hat", "hat_band"}) {
        const bool takes = (klass == CharacterClass::kDwarf && (std::string(key) == "helmet" || std::string(key) == "feather")) ||
                           (klass == CharacterClass::kAmazon && std::string(key) == "feather") ||
                           ((klass == CharacterClass::kElf || klass == CharacterClass::kWizard) && std::string(key) == "hood") ||
                           (klass == CharacterClass::kSorceress && (std::string(key) == "hat" || std::string(key) == "hat_band"));
        if (takes) look.SetPartHidden(key, hidden);
    }
}
bool HeadgearHidden(CharacterClass klass, const CustomLook& look) {
    const PartLook* part = look.Find(klass == CharacterClass::kDwarf || klass == CharacterClass::kAmazon ? "feather" :
                                     klass == CharacterClass::kSorceress ? "hat" : "hood");
    return part && part->hidden;
}

// There is no separate Headgear switch: a helmet, hat, hood, feather or horns is a part like any other, in Selected Part.
void TestNoHeadgear(const fs::path& base, const fs::path& source_dir) {
    for (const CharacterClass klass : kCharacterClasses) {
        for (const CustomPart& part : CustomPartsOf(klass)) {
            CHECK(part.key != "headgear" && part.label != "Headgear");
            CHECK(PartLabel(klass, part.key) == part.label);
        }
    }
    CHECK(PartLabel(CharacterClass::kFighter, "headgear") == "headgear"); // not a part of any class
    for (const auto& [klass, key, label] : {std::tuple{CharacterClass::kAmazon, "feather", "Feather"}, {CharacterClass::kElf, "hood", "Hood & Cape"},
                                            {CharacterClass::kDwarf, "helmet", "Helmet"}, {CharacterClass::kDwarf, "feather", "Feather"},
                                            {CharacterClass::kSorceress, "hat", "Hat"}, {CharacterClass::kWizard, "hood", "Hood"},
                                            {CharacterClass::kFighter, "helmet", "Helmet"}, {CharacterClass::kFighter, "horns", "Horns"}}) {
        const CustomPart* part = FindCustomPart(klass, key);
        CHECK(part && part->label == label);
    }
    // A look stored by an earlier build with the old switch loses it and keeps everything else.
    const fs::path user = base / "no_headgear_user";
    fs::remove_all(user);
    CustomStore store(CustomStorePath(user));
    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kSorceress};
    CustomLook old{true, 2, {}};
    old.Edit("headgear").hidden = true;
    old.SetPartColor("hair", Rgb{10, 20, 30});
    store.Set(key, old);
    CHECK(store.Save());
    CustomStore reloaded(CustomStorePath(user));
    CHECK(reloaded.Load());
    const std::optional<CustomLook> got = reloaded.Get(key);
    CHECK(got && !got->Find("headgear") && got->Find("hair") && got->Find("hair")->color == (Rgb{10, 20, 30}));

    // Two Sorceresses on one preset stay independent; the hat is hidden on the first alone.
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{4, 2}, {4, 2}}));
    CustomStore pair(CustomStorePath(user));
    CustomLook hat_hidden{true, 2, {}};
    hat_hidden.identity = IdentityFor(0, 0x1d);
    hat_hidden.SetPartHidden("hat", true);
    CustomLook native_hat{true, 2, {}};
    native_hat.identity = IdentityFor(0, 0x1e);
    pair.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kSorceress}, hat_hidden);
    pair.Set({"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kSorceress}, native_hat);
    std::vector<std::string> notes;
    const std::vector<CustomInstance> planned = PlanCustomInstances(pair, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes);
    CHECK(planned.size() == 1 && planned[0].key.character_slot == 0 && planned[0].look.Find("hat") && planned[0].look.Find("hat")->hidden);
    (void)source_dir;
}

void TestEditorBuildChoice() {
    const GameBuild* us100 = FindBuild("CUSA10454 1.00 USA");
    const GameBuild* jp102 = FindBuild("CUSA07001 1.02 Japan");
    CHECK(us100 && jp102);
    if (!us100 || !jp102) return;
    CHECK(std::string(us100->label) == "CUSA10454 1.00 USA" && std::string(jp102->label) == "CUSA07001 1.02 Japan");
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    CHECK(page.find("select_build") == std::string::npos && page.find("DrawBuild") == std::string::npos);
    CHECK(page.find("selected_build_ = DefaultBuildIndex(builds_);") != std::string::npos);
    CHECK(Count(page, "BeginCombo(\"##select_slot\"") == 1);
    for (const char* metadata : {"Tr(\"Title ID\")", "Tr(\"Version\")", "Tr(\"Prepared image\")", "Tr(\"Language archive\")",
                                 "Tr(\"Executable\")", "Tr(\"Game files\")", "Tr(\"SAVE0.DAT size\")"}) {
        CHECK(page.find(metadata) == std::string::npos);
    }
    CHECK(page.find("Tr(\"Save path\")") == std::string::npos && page.find("Tr(\"CRC32\")") == std::string::npos);
    CHECK(page.find("Editor: build ") == std::string::npos);
#endif
}

void TestEditorNumbers() {
    CHECK(kGoldRange.min == 0 && kGoldRange.max == 99999999 && kGoldRange.max == int(kMaxGold));
    CHECK(StepNumber(100, -1, kGoldRange) == 99 && StepNumber(100, 1, kGoldRange) == 101);
    CHECK(StepNumber(0, -1, kGoldRange) == 0);
    CHECK(StepNumber(99999999, 1, kGoldRange) == 99999999 && StepNumber(99999998, 1, kGoldRange) == 99999999);
    CHECK(StepNumber(2356557, 1, kGoldRange) == 2356558 && StepNumber(2356557, -1, kGoldRange) == 2356556);
    CHECK(ClampNumber(-5, kGoldRange) == 0 && ClampNumber(123456789, kGoldRange) == 99999999);
    CHECK(FormatThousands(0) == "0" && FormatThousands(100) == "100" && FormatThousands(1000) == "1,000");
    CHECK(FormatThousands(2356557) == "2,356,557" && FormatThousands(99999999) == "99,999,999");
    CHECK(FormatThousands(999) == "999" && FormatThousands(1234567) == "1,234,567");
    CHECK(ParseNumber("2,356,557", kGoldRange) == 2356557 && ParseNumber("42", kLevelRange) == 42);
    CHECK(ParseNumber("999999999999", kGoldRange) == 99999999 && ParseNumber("0", kLevelRange) == 1);
    CHECK(!ParseNumber("", kGoldRange) && !ParseNumber("12a", kGoldRange) && !ParseNumber(",", kGoldRange));
    CHECK(std::to_string(ParseNumber("1,000", kGoldRange).value()) == "1000"); // separators are never stored

    CHECK(kLevelRange.min == 1 && kLevelRange.max == 255);
    CHECK(StepNumber(42, 1, kLevelRange) == 43 && StepNumber(42, -1, kLevelRange) == 41);
    CHECK(StepNumber(1, -1, kLevelRange) == 1 && StepNumber(255, 1, kLevelRange) == 255);
    CHECK(StepNumber(15, 1, kSkillPointRange) == 16 && StepNumber(15, -1, kSkillPointRange) == 14);
    CHECK(StepNumber(0, -1, kSkillPointRange) == 0 && StepNumber(kMaxSkillPoints, 1, kSkillPointRange) == kMaxSkillPoints);
    CHECK(StepNumber(300, 1, kHpRange) == 301 && StepNumber(300, -1, kHpRange) == 299);
    CHECK(StepNumber(kMaxHp, 1, kHpRange) == kMaxHp && StepNumber(0, -1, kHpRange) == 0);

    HpValues hp{300, 300};
    CHECK(WithCurrentHp(hp, 301).current == 300);             // Current never exceeds Max
    CHECK(WithCurrentHp(hp, 299).current == 299 && WithCurrentHp(hp, -4).current == 0);
    hp = WithMaxHp(hp, 299);                                  // lowering Max lowers Current
    CHECK(hp.max == 299 && hp.current == 299);
    hp = WithMaxHp({100, 300}, 500);                          // raising Max keeps Current
    CHECK(hp.max == 500 && hp.current == 100);
    CHECK(WithMaxHp({10, 10}, 70000).max == kMaxHp && WithMaxHp({10, 10}, -1).max == 0 && WithMaxHp({10, 10}, -1).current == 0);

    // The model setters take exactly the stepped values.
    SaveModel model = ModelWithColors({{1, 2}, {4, 0}});
    CHECK(model.SetGold(0, 99999999) && !model.SetGold(0, 100000000));
    CHECK(model.SetLevel(0, 0, StepNumber(255, 1, kLevelRange)) && model.Character(0, 0)->level_stored == 254);
    const CharacterView* eppie = model.Character(0, 0);
    const HpValues next = WithMaxHp({eppie->hp_current, eppie->hp_max}, eppie->hp_max - 1);
    CHECK(model.SetHp(0, 0, uint16_t(next.current), uint16_t(next.max)) && model.Character(0, 0)->hp_current == model.Character(0, 0)->hp_max);

#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t start = page.find("bool EditorPage::NumberControl(");
    const std::string control = page.substr(start, page.find("\n}\n", start) - start);
    CHECK(control.find("StepNumber(*value, -1, range)") != std::string::npos && control.find("StepNumber(*value, 1, range)") != std::string::npos);
    CHECK(control.find("CommitTypedNumber(") != std::string::npos);
    for (const char* field : {"NumberControl(ui, \"level\", &level, kLevelRange",
                              "NumberControl(ui, \"skill_points\"", "NumberControl(ui, \"hp_current\"", "NumberControl(ui, \"hp_max\""}) {
        CHECK(page.find(field) != std::string::npos);
    }
    CHECK(page.find("ImGui::SliderInt(\"##value\"") != std::string::npos && page.find("ImGui::DragInt(\"##value\"") != std::string::npos);
    CHECK(page.find("WithMaxHp(") != std::string::npos && page.find("WithCurrentHp(") != std::string::npos);
#endif
}

void TestEditorCharacterNavigation(const fs::path& base) {
    CharacterNav nav;
    CHECK(!nav.editing() && nav.open() == -1); // the first state is the list
    nav.Open(2);
    CHECK(nav.editing() && nav.open() == 2);
    nav.Back();
    CHECK(!nav.editing());

    const fs::path user = base / "nav_user";
    const SaveModel model = ModelWithColors({{1, 2}, {4, 0}});
    const std::vector<uint8_t> original(model.bytes().begin(), model.bytes().end());
    const fs::path file = WriteEditableSave(user, original);
    SaveEdit edit = OpenEdit(user);
    nav.Open(1);
    CHECK(edit.working().SetHp(0, 1, 10, 20) && edit.working().SetSkillPoints(0, 1, 7));
    nav.Back();
    nav.Open(0);
    CHECK(edit.dirty() && edit.working().Character(0, 1)->skill_points == 7 && edit.working().Character(0, 1)->hp_current == 10);
    nav.Back();
    CHECK(edit.dirty()); // edits wait in the working copy until Apply
    std::vector<uint8_t> on_disk;
    CHECK(ReadBytes(file, on_disk) && on_disk == original);
    CHECK(ListBackups(BackupFolder(user)).empty());

    const CharacterView& row = *model.Character(0, 0);
    const CharacterRowText text = DescribeCharacterRow(row, "Amazon", "Lv", "Slot");
    CHECK(text.name == row.name && text.detail == "Amazon \xC2\xB7 Lv 15 \xC2\xB7 Slot 1");
    CHECK(DescribeCharacterRow(*model.Character(0, 1), "Sorceress", "Nv", "Slot").detail == "Sorceress \xC2\xB7 Nv 1 \xC2\xB7 Slot 2");

#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const std::string header = ReadSource("launcher/editor_page.h");
    const size_t dispatch = page.find("void EditorPage::DrawCharacter(");
    const std::string draw = page.substr(dispatch, page.find("\n}\n", dispatch) - dispatch);
    CHECK(draw.find("if (nav_.editing())") != std::string::npos && draw.find("DrawCharacterEditor(ui)") < draw.find("DrawCharacterList(ui)"));
    // A row opens the editor; the editor opens with Back to Characters; only the list draws the rows.
    CHECK(page.find("SelectCharacter(character.slot);") != std::string::npos);
    CHECK(page.find("void EditorPage::SelectCharacter(int character) {\n    selected_character_ = character;\n    nav_.Open(character);") != std::string::npos);
    const size_t list = page.find("void EditorPage::DrawCharacterList(");
    const size_t editor = page.find("void EditorPage::DrawCharacterEditor(");
    const std::string list_body = page.substr(list, editor - list);
    const std::string editor_body = page.substr(editor, page.find("\n}\n", editor) - editor);
    CHECK(list_body.find("SelectedSlot()->characters") != std::string::npos && editor_body.find("SelectedSlot()->characters") == std::string::npos);
    CHECK(editor_body.find("Tr(\"Back to Characters\")") != std::string::npos && editor_body.find("nav_.Back()") != std::string::npos);
    CHECK(editor_body.find("Tr(\"Back to Characters\")") < editor_body.find("DrawArt("));
    CHECK(editor_body.find("(ui, \"Gold\", false") != std::string::npos &&
          editor_body.find("SetGold(selected_slot_") != std::string::npos);
    CHECK(editor_body.find("ApplyChanges") == std::string::npos && editor_body.find("edit_->Apply") == std::string::npos);
    CHECK(editor_body.find("InputText(\"##name\"") != std::string::npos && editor_body.find("NumberControl(ui, \"name\"") == std::string::npos);
    CHECK(header.find("CharacterNav nav_;") != std::string::npos);
    // The slot is part of the compact text, never a lone value at the far right of the row.
    CHECK(list_body.find("DescribeCharacterRow(") != std::string::npos && list_body.find("slot_text") == std::string::npos);
    CHECK(list_body.find("size.x - pad") == std::string::npos && list_body.find("slot_size") == std::string::npos);
    CHECK(list_body.find("art_->Portrait(") != std::string::npos);
    // Moving between characters never asks to apply or discard.
    CHECK(page.find("PendingSwitch::kCharacter") == std::string::npos && header.find("kSlot, kCharacter") == std::string::npos);
#endif
}

void TestEditorHeaderLayout() {
    const ActionRow clean = ActionRowFor(false), dirty = ActionRowFor(true);
    CHECK(std::string(clean.status).empty() && std::string(dirty.status) == "Unsaved changes");
    for (const float scale : {1.0f, 1.25f, 1.5f, 2.25f}) {
        const float available = 1026.0f * scale;
        const float left_width = 320.0f * scale;
        const float status_width = 116.0f * scale;
        const float frame_height = trg::layout::kControlHeight * scale;
        const float spacing_x = 8.0f * scale;
        const float spacing_y = trg::layout::kItemGap * scale;
        const EditorHeaderGeometry clean_geom =
            LayoutEditorHeader(false, available, left_width, status_width, scale, frame_height, spacing_x, spacing_y);
        const EditorHeaderGeometry dirty_geom =
            LayoutEditorHeader(true, available, left_width, status_width, scale, frame_height, spacing_x, spacing_y);
        CHECK(clean_geom.header_y == dirty_geom.header_y);
        CHECK(clean_geom.header_height == dirty_geom.header_height);
        CHECK(clean_geom.tabs_y == dirty_geom.tabs_y);
        CHECK(clean_geom.body_y == dirty_geom.body_y);
        CHECK(clean_geom.controls.pair_offset == dirty_geom.controls.pair_offset);
        CHECK(clean_geom.controls.pair_width == dirty_geom.controls.pair_width);
        CHECK(clean_geom.controls.apply_x == dirty_geom.controls.apply_x);
        CHECK(clean_geom.controls.discard_x == dirty_geom.controls.discard_x);
        CHECK(clean_geom.controls.status_gap == dirty_geom.controls.status_gap);
        CHECK(clean_geom.controls.status_x == dirty_geom.controls.status_x);
        CHECK(clean_geom.controls.status_width == dirty_geom.controls.status_width);
        // Apply and Discard sit on the Editor title row, centred in the header width, with status reserved on the right.
        const float title_center_y = (trg::layout::kContentTop + trg::layout::kTextPage * 0.5f) * scale;
        CHECK(std::abs((clean_geom.header_y + frame_height * 0.5f) - title_center_y) <= 1.0f);
        CHECK(clean_geom.header_y + frame_height <= clean_geom.tabs_y);
        CHECK(clean_geom.tabs_y == (trg::layout::kContentTop + trg::layout::kTextPage + trg::layout::kItemGap) * scale);
        CHECK(clean_geom.controls.apply_x < clean_geom.controls.discard_x);
        CHECK(clean_geom.controls.apply_x > left_width);
        CHECK(std::abs(clean_geom.controls.pair_offset * 2.0f + clean_geom.controls.pair_width - available) < 0.01f);
        CHECK(clean_geom.controls.status_x >= clean_geom.controls.discard_x + 170.0f * scale);
        CHECK(std::abs(clean_geom.controls.status_x + clean_geom.controls.status_width - available) < 0.01f);
    }
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t start = page.find("void EditorPage::DrawChanges(");
    const std::string row = page.substr(start, page.find("\n}\n", start) - start);
    CHECK(Count(row, "size)") >= 2 && row.find("ImGui::Dummy(ImVec2(layout.status_gap, height))") != std::string::npos);
    CHECK(row.find("ImGui::Dummy(ImVec2(layout.status_width, height))") != std::string::npos);
    CHECK(row.find("LayoutEditorHeader(dirty(), available, left_width, status_width") != std::string::npos);
    CHECK(row.find("header->Pos.y + geom.header_y") != std::string::npos);
    CHECK(row.find("ui.Spacer(") == std::string::npos);
    CHECK(row.find("const ImVec2 size(170.0f * scale, 0.0f);") != std::string::npos);
    const size_t draw = page.find("void EditorPage::Draw(");
    const std::string body = page.substr(draw, page.find("\n}\n", draw) - draw);
    CHECK(body.find("DrawChanges(ui);") < body.find("DrawCharacter(ui);"));
    CHECK(Count(body, "ui.Spacer(") == 0);
    CHECK(Count(page, "ImGui::BeginChild(") == 1);
#endif
}

void TestEditorResponsiveLayout() {
    const float gap = 8.0f;
    CHECK(GridColumns(900.0f, kCardMinWidth, gap, 2) == 2 && GridColumns(760.0f, kCardMinWidth, gap, 2) == 2);
    CHECK(GridColumns(2.0f * kCardMinWidth + gap, kCardMinWidth, gap, 2) == 2);
    CHECK(GridColumns(2.0f * kCardMinWidth + gap - 1.0f, kCardMinWidth, gap, 2) == 1);
    CHECK(GridColumns(400.0f, kCardMinWidth, gap, 2) == 1 && GridColumns(10.0f, kCardMinWidth, gap, 2) == 1);
    CHECK(GridColumns(5000.0f, kCardMinWidth, gap, 2) == 2); // never more columns than asked
    for (const float width : {320.0f, 500.0f, 620.0f, 700.0f, 1000.0f, 1600.0f}) {
        const int columns = GridColumns(width, kCardMinWidth, gap, 2);
        const float cell = GridCellWidth(width, gap, columns, kCardMaxWidth);
        CHECK(cell <= kCardMaxWidth);
        CHECK(columns == 1 || cell >= kCardMinWidth);                          // cards are never cramped
        CHECK(float(columns) * cell + float(columns - 1) * gap <= width + 0.01f); // nothing overflows sideways
    }
    for (const float scale : {1.0f, 1.5f, 2.25f}) { // thresholds follow the width actually available at each scale
        CHECK(GridColumns(1000.0f, kCardMinWidth * scale, gap, 2) == (1000.0f >= 2.0f * kCardMinWidth * scale + gap ? 2 : 1));
    }

    // The slot stays inside the compact card text.
    const SaveModel model = ModelWithColors({{1, 2}});
    const CharacterRowText row = DescribeCharacterRow(*model.Character(0, 0), "Amazon", "Lv", "Slot");
    CHECK(row.detail.find("Slot 1") != std::string::npos && row.detail.find("Amazon") == 0);
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t list = page.find("void EditorPage::DrawCharacterList(");
    const size_t editor = page.find("void EditorPage::DrawCharacterEditor(");
    const std::string list_body = page.substr(list, editor - list);
    const std::string editor_body = page.substr(editor, page.find("\n}\n", editor) - editor);
    CHECK(list_body.find("GridColumns(available, kCardMinWidth * scale") != std::string::npos);
    CHECK(list_body.find("GridCellWidth(available, gap, columns, kCardMaxWidth * scale)") != std::string::npos);
    CHECK(list_body.find("ImGui::SameLine()") != std::string::npos && list_body.find("Indent(") == std::string::npos);
    CHECK(list_body.find("slot_text") == std::string::npos && list_body.find("size.x - pad") == std::string::npos);
    CHECK(editor_body.find("BeginTable(") == std::string::npos);
    CHECK(editor_body.find("ImGuiTableFlags_ScrollX") == std::string::npos && editor_body.find("ImGuiTableFlags_ScrollY") == std::string::npos);
    CHECK(Count(page, "ImGui::BeginChild(") == 1);
#endif
}

void TestEditorNumberControlLook() {
    CHECK(kNumberGlyphRatio >= 0.45f && kNumberGlyphThickness >= 2.0f);
    CHECK(NumberHasThumb(kLevelRange) && NumberHasThumb(kSkillPointRange) && NumberHasThumb(kHpRange) && NumberHasThumb({0, 300}));
    CHECK(kNumberThumbMinWidth >= 12.0f); // Level 1 still shows a real handle
    CHECK(StepNumber(1000, 1, kGoldRange) == 1001 && StepNumber(1000, -1, kGoldRange) == 999); // a huge range keeps single steps

    const auto gold_span = [](float min, float max, int value, float grab) {
        return SliderGrabSpan(min, max, kGoldRange, value, grab);
    };
    const Span gold_zero = gold_span(0.0f, 1000.0f, 0, kNumberThumbMinWidth);
    const Span gold_one = gold_span(0.0f, 1000.0f, 1, kNumberThumbMinWidth);
    const Span gold_low = gold_span(0.0f, 1000.0f, 443837, kNumberThumbMinWidth);
    const Span gold_middle = gold_span(0.0f, 1000.0f, 50000000, kNumberThumbMinWidth);
    const Span gold_max = gold_span(0.0f, 1000.0f, kMaxGold, kNumberThumbMinWidth);
    CHECK(gold_zero.min >= 0.0f && gold_max.max <= 1000.0f);
    CHECK(gold_one.min >= gold_zero.min && gold_one.min - gold_zero.min < 0.01f); // visible at the minimum edge
    CHECK(gold_low.min > gold_zero.min + 1.0f); // 443837 is not collapsed by integer division
    CHECK(std::abs((gold_middle.min + gold_middle.max) * 0.5f - 500.0f) < 0.5f);
    CHECK((gold_max.min + gold_max.max) * 0.5f > 950.0f);
    const float gold_width = gold_zero.max - gold_zero.min;
    for (const Span span : {gold_one, gold_low, gold_middle, gold_max})
        CHECK(std::abs((span.max - span.min) - gold_width) < 0.01f); // a constant-width marker
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
        const Span span = gold_span(0.0f, 1000.0f * scale, 50000000, kNumberThumbMinWidth * scale);
        CHECK(std::abs((span.min + span.max) * 0.5f - 500.0f * scale) < 1.0f);
        CHECK(std::abs((span.max - span.min) - kNumberThumbMinWidth * scale) < 0.01f);
    }

#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t start = page.find("bool EditorPage::NumberControl(");
    const std::string control = page.substr(start, page.find("\n}\n", start) - start);
    CHECK(control.find("ImGui::Button(\"##minus\", ImVec2(button, height))") != std::string::npos);
    CHECK(control.find("ImGui::Button(\"##plus\", ImVec2(button, height))") != std::string::npos);
    CHECK(control.find("const float height = ImGui::GetFrameHeight();") != std::string::npos && control.find("kNumberGlyphRatio") != std::string::npos);
    CHECK(control.find("StepNumber(*value, -1, range)") != std::string::npos && control.find("StepNumber(*value, 1, range)") != std::string::npos);
    CHECK(control.find("##minus") < control.find("SliderInt(\"##value\"") && control.find("SliderInt(\"##value\"") < control.find("##plus"));
    CHECK(control.find("DragInt(\"##value\", &shown, drag_speed") != std::string::npos);
    CHECK(control.find("const bool thumb = positional_marker || NumberHasThumb(range);") != std::string::npos);
    CHECK(control.find("ImGuiStyleVar_GrabMinSize, grab_min") != std::string::npos && control.find("grab_min = kNumberThumbMinWidth * scale") != std::string::npos);
    CHECK(control.find("ProgressFraction") == std::string::npos && control.find("AddRectFilled") == std::string::npos);
    CHECK(control.find("InvisibleButton") == std::string::npos && control.find("drag_remainder_") == std::string::npos);
    CHECK(control.find("color = IM_COL32_WHITE;") != std::string::npos && control.find("GetColorU32(accent)") != std::string::npos && control.find("NoInput") != std::string::npos);
    CHECK(control.find("FormatThousands") != std::string::npos && control.find("CommitTypedNumber(") != std::string::npos);
    CHECK(control.find("SetTooltip") == std::string::npos);
    CHECK(page.find("Drag to adjust") == std::string::npos);
    CHECK(ReadSource("launcher/localization/pt_br_ui_text.cpp").find("Drag to adjust") == std::string::npos);
    CHECK(Count(page, "NumberControl(ui, ") == 7); // Gold, Level, Skill Points, HP and the stat rows share it
    const size_t editor_start = page.find("void EditorPage::DrawCharacterEditor(");
    const std::string editor = page.substr(editor_start, page.find("\n}\n", editor_start) - editor_start);
    CHECK(editor.find("NumberControl(ui, \"gold\", &gold, kGoldRange, 0.25f, changed_style(gold_changed), true)") !=
          std::string::npos);
#endif
}

void TestEditorDirtyFields() {
    CHECK(FieldStyleFor(5, 5) == FieldStyle::kClean);
    CHECK(FieldStyleFor(5, 6) == FieldStyle::kChanged);
    CHECK(FieldStyleFor(5, 7) == FieldStyle::kChanged && FieldStyleFor(5, 8) == FieldStyle::kChanged); // against the saved value
    CHECK(FieldStyleFor(5, 5) == FieldStyle::kClean);                                                  // reverted
    CHECK(FieldStyleFor(uint32_t(100), uint32_t(101)) == FieldStyle::kChanged && FieldStyleFor(uint32_t(100), uint32_t(100)) == FieldStyle::kClean);
    CHECK(FieldStyleFor(std::string("Eppie"), std::string("Eppi")) == FieldStyle::kChanged);
    CHECK(FieldStyleFor(std::string("Eppie"), std::string("Eppie")) == FieldStyle::kClean);

    // The same through the model: every field follows the persisted value, and reverting clears it.
    const fs::path user = fs::temp_directory_path() / "dcp_save_editor_tests" / "dirty_user";
    const SaveModel model = ModelWithColors({{1, 2}, {4, 0}});
    WriteEditableSave(user, std::vector<uint8_t>(model.bytes().begin(), model.bytes().end()));
    SaveEdit edit = OpenEdit(user);
    const auto character = [&] { return *edit.working().Character(0, 0); };
    const auto saved = [&] { return *edit.persisted().Character(0, 0); };
    const int level = SaveModel::DisplayedLevel(saved().level_stored);
    CHECK(FieldStyleFor(saved().level_stored, character().level_stored) == FieldStyle::kClean);
    CHECK(edit.working().SetLevel(0, 0, level + 1));
    CHECK(FieldStyleFor(saved().level_stored, character().level_stored) == FieldStyle::kChanged);
    CHECK(edit.working().SetLevel(0, 0, level + 3));
    CHECK(FieldStyleFor(saved().level_stored, character().level_stored) == FieldStyle::kChanged);
    CHECK(edit.working().SetLevel(0, 0, level));
    CHECK(FieldStyleFor(saved().level_stored, character().level_stored) == FieldStyle::kClean && !edit.dirty());

    CHECK(edit.working().SetSkillPoints(0, 0, saved().skill_points + 1));
    CHECK(FieldStyleFor(saved().skill_points, character().skill_points) == FieldStyle::kChanged && edit.dirty());
    CHECK(edit.working().SetSkillPoints(0, 0, saved().skill_points));
    CHECK(FieldStyleFor(saved().skill_points, character().skill_points) == FieldStyle::kClean && !edit.dirty());

    const uint16_t hp = saved().hp_current, hp_max = saved().hp_max;
    CHECK(edit.working().SetHp(0, 0, uint16_t(hp - 1), hp_max));
    CHECK(FieldStyleFor(saved().hp_current, character().hp_current) == FieldStyle::kChanged);
    CHECK(FieldStyleFor(saved().hp_max, character().hp_max) == FieldStyle::kClean);
    const HpValues lowered = WithMaxHp({character().hp_current, character().hp_max}, hp_max - 5); // Max below Current drags Current
    CHECK(edit.working().SetHp(0, 0, uint16_t(lowered.current), uint16_t(lowered.max)));
    CHECK(FieldStyleFor(saved().hp_max, character().hp_max) == FieldStyle::kChanged);
    CHECK(FieldStyleFor(saved().hp_current, character().hp_current) == FieldStyle::kChanged && character().hp_current <= character().hp_max);
    CHECK(edit.working().SetHp(0, 0, hp, hp_max));
    CHECK(FieldStyleFor(saved().hp_current, character().hp_current) == FieldStyle::kClean &&
          FieldStyleFor(saved().hp_max, character().hp_max) == FieldStyle::kClean && !edit.dirty());

    const uint32_t gold = edit.persisted().Slot(0)->gold;
    CHECK(edit.working().SetGold(0, gold + 1));
    CHECK(FieldStyleFor(edit.persisted().Slot(0)->gold, edit.working().Slot(0)->gold) == FieldStyle::kChanged);
    CHECK(edit.working().SetGold(0, gold));
    CHECK(FieldStyleFor(edit.persisted().Slot(0)->gold, edit.working().Slot(0)->gold) == FieldStyle::kClean && !edit.dirty());

    CHECK(edit.working().SetName(0, 0, "Eppi"));
    CHECK(FieldStyleFor(saved().name, character().name) == FieldStyle::kChanged);
    CHECK(edit.working().SetName(0, 0, saved().name));
    CHECK(FieldStyleFor(saved().name, character().name) == FieldStyle::kClean && !edit.dirty());

#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    CHECK(page.find("saved->level_stored != character.level_stored") != std::string::npos);
    CHECK(page.find("saved->skill_points != character.skill_points") != std::string::npos);
    CHECK(page.find("saved->hp_current != character.hp_current") != std::string::npos);
    CHECK(page.find("saved->hp_max != character.hp_max") != std::string::npos);
    CHECK(page.find("FieldStyleFor(saved->name, character.name)") != std::string::npos);
    CHECK(page.find("edit_->persisted().Slot(selected_slot_)") != std::string::npos);
    CHECK(page.find("SetGold(selected_slot_") != std::string::npos);
    CHECK(page.find("edit_->persisted()") != std::string::npos);
#endif
}

std::string FunctionBody(const std::string& page, const std::string& signature);

void TestEditorSummary() {
    const SaveModel model = ModelWithColors({{1, 2}});
    const CharacterView saved = *model.Character(0, 0);
    CharacterView working = saved;
    CharacterIdentity identity = DescribeIdentity(working, &saved, "Amazon", "Lv", "Slot");
    CHECK(identity.name == saved.name && identity.parts.size() == 3);
    CHECK(identity.parts[0].text == "Amazon" && identity.parts[1].text == "Lv 15" && identity.parts[2].text == "Slot 1");
    CHECK(!identity.parts[0].changed && !identity.parts[1].changed && !identity.parts[2].changed);

    working.level_stored = uint8_t(saved.level_stored + 1);
    identity = DescribeIdentity(working, &saved, "Amazon", "Lv", "Slot");
    CHECK(identity.parts[1].text == "Lv 16" && identity.parts[1].changed); // working level, marked
    working.level_stored = saved.level_stored;
    identity = DescribeIdentity(working, &saved, "Amazon", "Lv", "Slot");
    CHECK(identity.parts[1].text == "Lv 15" && !identity.parts[1].changed); // back to normal
    // The base colour is never part of the identity, changed or not.
    working.color = uint8_t((saved.color + 1) % kNativeColorCount);
    identity = DescribeIdentity(working, &saved, "Amazon", "Lv", "Slot");
    CHECK(identity.parts.size() == 3 && !identity.parts[0].changed && !identity.parts[1].changed && !identity.parts[2].changed);
    for (const IdentityPart& part : identity.parts) {
        for (const char* colour : {"Blonde", "Rose", "Platinum", "Silky"}) CHECK(part.text.find(colour) == std::string::npos);
    }
    CHECK(!DescribeIdentity(working, nullptr, "Amazon", "Lv", "Slot").parts[1].changed);
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const std::string editor = FunctionBody(page, "void EditorPage::DrawCharacterEditor(");
    CHECK(editor.find("DescribeIdentity(character, saved,") != std::string::npos);
    CHECK(page.find("part.changed ? ImGui::GetColorU32(ui.theme().accent)") != std::string::npos && editor.find("DrawIdentity(") != std::string::npos);
    CHECK(editor.find("Unsaved changes") == std::string::npos && editor.find("ColorName(") == std::string::npos);
    const std::string draw = FunctionBody(page, "void EditorPage::DrawIdentity(");
    CHECK(draw.find("IdentityLineOf(ui, 0.0f)") != std::string::npos);
    CHECK(Count(draw, "draw->AddText(") == 3 && draw.find("at.y + line.name_y") != std::string::npos &&
          draw.find("at.y + line.detail_y") != std::string::npos);
    const std::string size = FunctionBody(page, "ImVec2 EditorPage::IdentitySize(");
    CHECK(size.find("IdentityLineOf(ui, 0.0f).height") != std::string::npos);
    const std::string line = FunctionBody(page, "IdentityLine EditorPage::IdentityLineOf(");
    CHECK(Count(line, "GetFontBaked()->Ascent") == 2 && line.find("LayoutIdentityLine(") != std::string::npos);
    CHECK(Count(page, "DrawIdentity(ui, ") == 2 && editor.find("(layout.height - text_size.y) * 0.5f") != std::string::npos);
    const std::string view = FunctionBody(page, "void EditorPage::DrawAppearance(");
    CHECK(Count(view, "DrawIdentity(") == 1 && view.find("ui.Spacer(") == std::string::npos && view.find("ColorName(") == std::string::npos);
    CHECK(view.find("ImGui::Dummy(identity_size);") < view.find("DrawCustom(ui, character, look);"));
#endif
}

void TestEditorHeaderRow() {
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t start = page.find("void EditorPage::DrawCharacterEditor(");
    const std::string editor = page.substr(start, page.find("\n}\n", start) - start);
    const size_t back = editor.find("Tr(\"Back to Characters\")");
    const size_t title = editor.find("Tr(\"Character Editor\")");
    const size_t portrait = editor.find("DrawArt(");
    CHECK(back != std::string::npos && title != std::string::npos);
    CHECK(title < back && back < portrait);
    CHECK(Count(editor, "ui.Heading(") == 1 && editor.find("ui.Heading(Tr(\"Stats\"));") != std::string::npos);
    CHECK(editor.find("LayoutCharacterSummary(") != std::string::npos);
    CHECK(page.find("DrawChanges(ui);") < page.find("DrawCharacter(ui);"));
    const size_t row_start = page.find("void EditorPage::DrawChanges(");
    const std::string row = page.substr(row_start, page.find("\n}\n", row_start) - row_start);
    CHECK(row.find("return;") == std::string::npos && row.find("ui.Spacer(") == std::string::npos);
    CHECK(Count(page, "ImGui::BeginChild(") == 1 && Count(page, "ImGui::BeginTable(") == 1);
#endif
}

void TestEditorCompactLayout() {
    // Game Build: label left, selector on the right 58%; stacked only when narrow.
    const LabelRowLayout wide = LayoutLabelRow(900.0f, 1.0f);
    CHECK(!wide.stacked && std::abs(wide.control_width - 900.0f * kRowControlFraction) < 0.01f);
    CHECK(wide.control_offset > 300.0f && wide.control_offset + wide.control_width <= 900.0f + 0.01f);
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
        for (const float width : {300.0f, 480.0f, 700.0f, 1200.0f, 2000.0f}) {
            const LabelRowLayout row = LayoutLabelRow(width, scale);
            CHECK(row.control_offset + row.control_width <= width + 0.01f && row.control_width > 0.0f); // no overflow
            CHECK(row.stacked == (width < kRowStackWidth * scale));
            CHECK(!row.stacked || (row.control_offset == 0.0f && row.control_width == width));
        }
    }
    CHECK(LayoutLabelRow(kRowStackWidth - 1.0f, 1.0f).stacked && !LayoutLabelRow(kRowStackWidth, 1.0f).stacked);

    // Header: the right-hand button is pushed to the far edge.
    CHECK(RightAlignGap(800.0f, 120.0f, 160.0f) == 520.0f && RightAlignGap(200.0f, 120.0f, 160.0f) == 0.0f);

    // Appearance: wide gives the controls more room, narrow stacks; the preview is smaller and keeps its aspect.
    CHECK(AppearanceColumns(900.0f, 1.0f) == 2 && AppearanceColumns(500.0f, 1.0f) == 1);
    CHECK(AppearanceColumns(1000.0f, 1.5f) == 2 && AppearanceColumns(900.0f, 2.25f) == 1);
    CHECK(kControlsColumnWeight > kPreviewColumnWeight && std::abs(kPreviewColumnWeight + kControlsColumnWeight - 1.0f) < 0.001f);
    for (const float width : {700.0f, 900.0f, 1400.0f}) {
        const float old_height = std::clamp(width * 0.5f * 1.3f, 280.0f, 620.0f); // the previous half-width column
        const float height = PreviewHeight(width * kPreviewColumnWeight, 1.0f);
        CHECK(height <= old_height * 0.8f && height >= old_height * 0.65f);
    }
    CHECK(PreviewHeight(5000.0f, 1.0f) == 440.0f && PreviewHeight(1.0f, 2.0f) == 440.0f);
    SpriteImage image;
    image.width = 412;
    image.height = 562;
    const float box_w = 300.0f, box_h = 400.0f;
    const float scale = std::min(box_w / float(image.width), box_h / float(image.height));
    CHECK(std::abs(float(image.width) * scale / (float(image.height) * scale) - float(image.width) / float(image.height)) < 0.0001f);
    for (const float s : {0.4f, 0.55f, 1.0f}) {
        const ImagePoint p = MapToImage(110.0f + 100.0f * s, 40.0f + 200.0f * s, 110.0f, 40.0f, s);
        CHECK(p.x == 100 && p.y == 200); // a pixel of the image is found again at any scale
        const ImagePoint origin = MapToImage(110.0f, 40.0f, 110.0f, 40.0f, s);
        CHECK(origin.x == 0 && origin.y == 0);
    }

    // Numeric controls: compact, a large glyph, the bar, the dirty colour and the exact step are kept.
    CHECK(kNumberGlyphRatio >= 0.45f);

    // A stored look keeps its edits through the enabled flag.
    const fs::path user = fs::temp_directory_path() / "dcp_save_editor_tests" / "custom_toggle";
    fs::remove_all(user);
    CustomStore store(CustomStorePath(user));
    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kAmazon};
    CustomLook look{true, 2, {}};
    look.Edit("hair").color = Rgb{10, 20, 30};
    store.Set(key, look);
    CustomLook collapsed = *store.Get(key);
    collapsed.enabled = false;
    store.Set(key, collapsed);
    CHECK(store.Get(key) && !store.Get(key)->enabled && store.Get(key)->parts == look.parts);
    CustomLook back = *store.Get(key);
    back.enabled = true;
    store.Set(key, back);
    CHECK(*store.Get(key) == look);

#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    // Save Data: one compact row, label left and the save choice right, no CRC line.
    const std::string build = FunctionBody(page, "void EditorPage::DrawSaveData(");
    CHECK(build.find("ui.Heading(") == std::string::npos && build.find("LayoutLabelRow(") == std::string::npos);
    CHECK(build.find("Tr(\"Save Data\")") < build.find("BeginCombo(\"##select_slot\""));
    // The combo spans the Apply / Discard pair of the header: same left edge, same width.
    CHECK(build.find("header_pair_x_") != std::string::npos && build.find("SetNextItemWidth(width)") != std::string::npos);
    CHECK(build.find("float width = header_pair_width_;") != std::string::npos);
    const std::string changes = FunctionBody(page, "void EditorPage::DrawChanges(");
    CHECK(changes.find("header_pair_x_ = (body ? body->Pos.x : 0.0f) + layout.pair_offset;") != std::string::npos);
    CHECK(changes.find("header_pair_width_ = layout.pair_width;") != std::string::npos);
    CHECK(page.find("Tr(\"CRC32\")") == std::string::npos && page.find("info.crc") == std::string::npos);
    CHECK(ReadSource("launcher/save_data.cpp").find("SaveCrc32") != std::string::npos);
    CHECK(ReadSource("launcher/save_edit.cpp").find("Serialize") != std::string::npos);
    // The action row buttons use the standard frame height; Save Data never adds a dirty-only row.
    CHECK(page.find("const ImVec2 size(170.0f * scale, 0.0f);") != std::string::npos);
    CHECK(build.find("ui.Help(Tr(\"Apply or discard") == std::string::npos);
    CHECK(page.find("kCompact") == std::string::npos && page.find("ImGuiStyleVar_FramePadding") == std::string::npos);
    // Character Editor header: title on the left, Back to Characters right after it on the same row.
    const size_t editor_start = page.find("void EditorPage::DrawCharacterEditor(");
    const std::string editor = page.substr(editor_start, page.find("\n}\n", editor_start) - editor_start);
    CHECK(editor.find("TitleWithButton(ui, Tr(\"Character Editor\"), Tr(\"Back to Characters\"), ButtonIcon::kBack)") != std::string::npos);
    CHECK(Count(editor, "Tr(\"Character Editor\")") == 1);
    // Back to Characters sits right after the title: no width sums, no right alignment.
    const std::string title_row = FunctionBody(page, "bool EditorPage::TitleWithButton(");
    CHECK(title_row.find("AlignTextToFramePadding()") < title_row.find("TextUnformatted(title)"));
    CHECK(title_row.find("ImGui::SameLine();") < title_row.find("ImGui::Button(button)"));
    for (const char* push : {"GetContentRegionAvail", "RightAlignGap", "SetCursor", "Dummy(", "Spacer(", "SameLine(row"}) {
        CHECK(title_row.find(push) == std::string::npos);
    }
    // Both pages use the same title row; nothing right-aligns a header button any more.
    CHECK(page.find("bool EditorPage::HeaderRow(") == std::string::npos && page.find("LayoutHeaderRow") == std::string::npos);
    CHECK(Count(page, "TitleWithButton(ui, Tr(") == 2);
    // Appearance: responsive columns, resized preview, the custom controls beside it.
    const size_t app_start = page.find("void EditorPage::DrawAppearance(");
    const std::string appearance = page.substr(app_start, page.find("\n}\n", app_start) - app_start);
    CHECK(appearance.find("AppearanceColumns(") != std::string::npos && appearance.find("PreviewHeight(avail.x, scale)") != std::string::npos);
    CHECK(appearance.find("MapToImage(") != std::string::npos && appearance.find("DrawCustom(ui, character, look);") != std::string::npos);
    CHECK(appearance.find("ImGui::BeginChild(") == std::string::npos && Count(page, "ImGui::BeginChild(") == 1);
    const size_t custom_start = page.find("void EditorPage::DrawCustom(");
    const std::string custom_body = page.substr(custom_start, page.find("\n}\n", custom_start) - custom_start);
    CHECK(custom_body.find("ui.Heading(") == std::string::npos && custom_body.find("BeginChild") == std::string::npos);
    for (const char* control : {"DrawBaseColor(", "Tr(\"Selected Part\")", "Tr(\"Part Color\")", "Tr(\"Part Visibility\")",
                                "Tr(\"Reset Part\")", "DrawResetCustom("}) {
        CHECK(custom_body.find(control) != std::string::npos);
    }
#endif
}

void TestEditorFixedLayout() {
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
        const float button = 170.0f * scale, spacing = 8.0f * scale, frame_h = trg::layout::kControlHeight * scale;
        for (const float width : {700.0f * scale, 1000.0f * scale, 1600.0f * scale}) {
            const ActionRowLayout layout = LayoutActionRow(width, button, spacing, 0.0f, 110.0f * scale);
            CHECK(layout.pair_width == 2.0f * button + spacing);
            CHECK(layout.pair_offset > 0.0f);
            CHECK(layout.apply_x == layout.pair_offset && layout.discard_x == layout.pair_offset + button + spacing);
            CHECK(std::abs(layout.pair_offset * 2.0f + layout.pair_width - width) < 0.01f);
            CHECK(layout.pair_offset + layout.pair_width <= width + 0.01f);
            CHECK(std::abs(layout.status_x + layout.status_width - width) < 0.01f);
            const ActionRowLayout again = LayoutActionRow(width, button, spacing, 0.0f, 110.0f * scale);
            CHECK(again.pair_offset == layout.pair_offset && again.status_x == layout.status_x);
        }
        // Control column width and numeric control fit inside the compact right-side column (~34%..45% on a wide launcher).
        for (const float row_width : {800.0f * scale, 1006.0f * scale}) {
            const float control_w = trg::layout::ControlColumnWidth(row_width, scale);
            CHECK(control_w >= row_width * 0.33f && control_w <= row_width * 0.45f);
            const NumberControlLayout num = LayoutNumberControl(control_w, frame_h, spacing, scale);
            CHECK(num.height == frame_h && num.button_width == frame_h);
            CHECK(std::abs(num.total_width - control_w) < 0.01f);
            CHECK(num.field_width >= 48.0f * scale);
        }
    }
    CHECK(LayoutActionRow(100.0f, 170.0f, 8.0f).pair_offset == 0.0f);
    CHECK(RightAlignGap(900.0f, 0.0f, 120.0f) == 780.0f && RightAlignGap(900.0f, 0.0f, 0.0f) == 900.0f);
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const size_t start = page.find("void EditorPage::DrawChanges(");
    const std::string row = page.substr(start, page.find("\n}\n", start) - start);
    const size_t lead = row.find("ImGui::Dummy(ImVec2(layout.pair_offset");
    const size_t apply = row.find("Tr(\"Apply Changes\")");
    const size_t discard = row.find("Tr(\"Discard Changes\")");
    const size_t status = row.find("Tr(row.status)");
    CHECK(lead != std::string::npos && lead < apply && apply < discard && discard < status);
    CHECK(Count(page, "Tr(\"Apply Changes\")") == 3 && Count(page, "Tr(\"Discard Changes\")") == 2);
    CHECK(Count(row, "Tr(\"Apply Changes\")") == 2 && Count(row, "Tr(\"Discard Changes\")") == 1);
    CHECK(row.find("return;") == std::string::npos && row.find("ImGui::SameLine(0.0f, 0.0f);") != std::string::npos);
    CHECK(row.find("LayoutLabelRow") == std::string::npos);
    const size_t draw = page.find("void EditorPage::Draw(");
    const std::string body = page.substr(draw, page.find("\n}\n", draw) - draw);
    CHECK(body.find("DrawChanges(ui);") < body.find("DrawCharacter(ui);"));
    CHECK(Count(body, "DrawChanges(ui);") == 1 && Count(page, "Segmented(\"##editor_section\"") == 0);
    // Nothing conditional sits between the header and the body, so the pending state cannot move it.
    const size_t after_header = body.find("DrawChanges(ui);") + std::strlen("DrawChanges(ui);");
    const std::string between = body.substr(after_header, body.find("BeginChild(\"##editor_body\"") - after_header);
    CHECK(between.find("if (") == std::string::npos && between.find("Text") == std::string::npos);
    CHECK(page.find("FirstInvalidAppearance") == std::string::npos);

    // Character Editor: one compact trg::Ui row per field, label left, control right, stacked vertically.
    const size_t editor_start = page.find("void EditorPage::DrawCharacterEditor(");
    const std::string editor = page.substr(editor_start, page.find("\n}\n", editor_start) - editor_start);
    CHECK(editor.find("BeginTable(") == std::string::npos && editor.find("ImGui::TableNext") == std::string::npos);
    CHECK(editor.find("GridColumns(") == std::string::npos && editor.find("columns") == std::string::npos);
    CHECK(editor.find("LayoutLabelRow(") == std::string::npos && editor.find("kFieldMinWidth") == std::string::npos);
    CHECK(editor.find("ImGuiTableFlags_Scroll") == std::string::npos && editor.find("BeginChild") == std::string::npos);
    CHECK(editor.find("const auto label =") == std::string::npos);
    const size_t row_name = editor.find("(ui, \"Name\", true");
    const size_t name = editor.find("InputText(\"##name\"");
    const size_t row_level = editor.find("(ui, \"Level\", false");
    const size_t level = editor.find("NumberControl(ui, \"level\"");
    const size_t row_skill = editor.find("(ui, \"Skill Points\", false");
    const size_t skill = editor.find("NumberControl(ui, \"skill_points\"");
    const size_t row_gold = editor.find("(ui, \"Gold\", false");
    const size_t gold = editor.find("NumberControl(ui, \"gold\"");
    const size_t row_stats = editor.find("ui.Heading(Tr(\"Stats\"));");
    const size_t row_current = editor.find("(ui, \"Current HP\", false");
    const size_t current = editor.find("NumberControl(ui, \"hp_current\"");
    const size_t row_max = editor.find("(ui, \"Max HP\", false");
    const size_t maximum = editor.find("NumberControl(ui, \"hp_max\"");
    const size_t row_str = editor.find("stat_row(Tr(\"STR (Strength)\")");
    const size_t row_con = editor.find("stat_row(Tr(\"CON (Constitution)\")");
    const size_t row_dex = editor.find("stat_row(Tr(\"DEX (Dexterity)\")");
    const size_t row_int = editor.find("stat_row(Tr(\"INT (Intelligence)\")");
    const size_t row_mgr = editor.find("stat_row(Tr(\"MGR (Magic Resistance)\")");
    const size_t row_luc = editor.find("stat_row(Tr(\"LUC (Luck)\")");
    const size_t end_rows = editor.find("ui.EndRows();");
    CHECK(row_name != std::string::npos && row_name < name && name < row_level && row_level < level);
    CHECK(level < row_skill && row_skill < skill && skill < row_gold && row_gold < gold && gold < row_stats);
    CHECK(row_stats < row_current);
    CHECK(row_current < current && current < row_max && row_max < maximum && maximum < row_str);
    CHECK(row_str < row_con && row_con < row_dex && row_dex < row_int && row_int < row_mgr && row_mgr < row_luc);
    CHECK(row_luc < end_rows);
    for (const char* control : {"stat_strength", "stat_constitution", "stat_dexterity", "stat_intelligence",
                                "stat_magic_resistance", "stat_luck"}) {
        CHECK(editor.find(std::string("\"") + control + "\"") != std::string::npos);
    }
    // The numeric fields are the only authority: no separate override control or reset-to-native action exists.
    CHECK(editor.find("HP Override") == std::string::npos && editor.find("Use Game Value") == std::string::npos);
    CHECK(editor.find("Reset Override") == std::string::npos && editor.find("Auto") == std::string::npos);
    CHECK(page.find("HP Override") == std::string::npos && page.find("Use Game Value") == std::string::npos);
    CHECK(Count(editor, "const IntegrityFieldRow ") == 7 && Count(editor, "stat_row(") == 6 &&
          Count(editor, "ui.EndRows();") == 1);
    CHECK(Count(editor, ".DrawHint()") == 7 && editor.find("DrawFieldIntegrityMark") == std::string::npos);
    CHECK(editor.find("Gold is shared by every character in this DATA slot; editing it affects only the Gold Held Leaderboard.") != std::string::npos &&
          editor.find("Gameplay edits affect competitive Leaderboards, but do not prevent normal or online play.") != std::string::npos &&
          editor.find("Name and appearance changes are always safe.") != std::string::npos);
    CHECK(editor.find("stored value is level minus one") == std::string::npos);
    const std::string portuguese = ReadSource("launcher/localization/pt_br_ui_text.cpp");
    CHECK(portuguese.find("stored value is level minus one") == std::string::npos);
    for (const char* text : {"\nGold\tOuro\n", "\nGold belongs to this save data\tOuro pertence a este save\n",
                             "\nStats\tStatus\n", "\nSTR (Strength)\tFOR (For\xC3\xA7" "a)\n",
                             "\nCON (Constitution)\tCON (Constitui\xC3\xA7\xC3\xA3" "o)\n",
                             "\nDEX (Dexterity)\tDES (Destreza)\n",
                             "\nINT (Intelligence)\tINT (Intelig\xC3\xAAncia)\n",
                             "\nMGR (Magic Resistance)\tRM (Resist\xC3\xAAncia M\xC3\xA1gica)\n",
                             "\nLUC (Luck)\tSOR (Sorte)\n"}) {
        CHECK(portuguese.find(text) != std::string::npos);
    }
    CHECK(editor.find("TitleWithButton(ui, Tr(\"Character Editor\"), Tr(\"Back to Characters\"), ButtonIcon::kBack)") != std::string::npos);
    CHECK(editor.find("Button(Tr(\"Back to Characters\"), ") == std::string::npos);
    CHECK(page.find("1.35f") == std::string::npos && page.find("* 1.2f") == std::string::npos);
    CHECK(page.find("GridColumns(available, kCardMinWidth * scale") != std::string::npos);

    // Numeric control: standard height for minus, value and plus, yellow bar, step 1, dirty colour.
    CHECK(kNumberGlyphRatio >= 0.45f);
    CHECK(page.find("kNumberButtonHeightScale") == std::string::npos && page.find("kNumberBarHeightFraction") == std::string::npos);
    const size_t control_start = page.find("bool EditorPage::NumberControl(");
    const std::string control = page.substr(control_start, page.find("\n}\n", control_start) - control_start);
    CHECK(control.find("const float height = ImGui::GetFrameHeight();") != std::string::npos && control.find("const float button = height;") != std::string::npos);
    CHECK(control.find("LayoutNumberControl(") != std::string::npos);
    CHECK(control.find("ImGui::SetNextItemWidth(field)") != std::string::npos && control.find("ImVec2(button, height)") != std::string::npos);
    CHECK(control.find("StepNumber(*value, -1, range)") != std::string::npos && control.find("StepNumber(*value, 1, range)") != std::string::npos);
    CHECK(control.find("CommitTypedNumber(") != std::string::npos && control.find("FormatThousands") != std::string::npos);
    CHECK(control.find("SetTooltip") == std::string::npos && control.find("FieldStyle::kChanged") != std::string::npos);
    CHECK(page.find("full_frame_height_") == std::string::npos);

    // Character Editor header: title first, Back to Characters after it on the same row.
    const size_t title = editor.find("Tr(\"Character Editor\")");
    const size_t back = editor.find("Tr(\"Back to Characters\")");
    CHECK(title < back);
    CHECK(Count(page, "ImGui::BeginChild(") == 1);
#endif
}

std::string FunctionBody(const std::string& page, const std::string& signature) {
    const size_t start = page.find(signature);
    if (start == std::string::npos) return {};
    return page.substr(start, page.find("\n}\n", start) - start);
}

std::optional<std::pair<uint64_t, AppearancePrepared>> WaitForJob(AppearanceLoader& loader,
                                                                   std::chrono::seconds timeout = std::chrono::seconds(10)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    do {
        if (auto done = loader.Collect()) return done;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() < deadline);
    return std::nullopt;
}

void TestAppearanceLooks() {
    // Opening the page edits a custom look but stores nothing: no override is no entry, so nothing is dirty.
    const CustomLook fresh = EditableLook(std::nullopt, 3);
    CHECK(fresh.enabled && fresh.base == 3 && fresh.parts.empty() && !fresh.active());
    CustomLook dormant{false, 1, {}};
    dormant.SetPartColor("hair", {1, 2, 3});
    CHECK(EditableLook(dormant, 1).OverrideCount() == 0 && !EditableLook(dormant, 1).active()); // the runtime ignores it too
    CustomLook custom{true, 2, {}};
    custom.SetPartHidden("hat", true);
    CHECK(EditableLook(custom, 2) == custom);

    const CustomStore empty(CustomStorePath(fs::temp_directory_path() / "dcp_save_editor_tests" / "looks_user"));
    CustomStore working = empty;
    const CustomKey key{"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kSorceress};
    working.Set(key, StorableLook(fresh));
    CHECK(working == empty && !working.Get(key)); // zero overrides is the native preset
    CustomLook edited = fresh;
    edited.SetPartColor("hair", {9, 9, 9});
    working.Set(key, StorableLook(edited));
    CHECK(working.Get(key) && working.Get(key)->enabled && working.Get(key)->Find("hair"));
    edited.ResetOverrides(); // Reset Custom: part colours and visibility all go
    working.Set(key, StorableLook(edited));
    CHECK(working == empty);
    edited.SetPartHidden("hair", true);
    working.Set(key, StorableLook(edited));
    CHECK(working.Get(key)->Find("hair")->hidden);
    edited.ResetOverrides();
    working.Set(key, StorableLook(edited));
    CHECK(working == empty && !StorableLook(edited).enabled);
    CustomLook based = fresh; // a Base Color change alone stores nothing beyond the save's colour byte
    based.base = 4;
    working.Set(key, StorableLook(based));
    CHECK(working == empty);
    // Cancel of a picker opened with no stored look takes the colour back out.
    working.Set(key, StorableLook(custom));
    working.Set(key, std::optional<CustomLook>().value_or(CustomLook{}));
    CHECK(working == empty);

    CHECK(PartVisibilityLabel("Part Visibility", "Hair") == "Part Visibility (Hair)");
    CHECK(PartVisibilityLabel("Part Visibility", "Hat Band") == "Part Visibility (Hat Band)");
    CHECK(PartVisibilityLabel("Visibilidade da parte", "Pena") == "Visibilidade da parte (Pena)");
    CHECK(PartVisibilityLabel("Part Visibility", "") == "Part Visibility");
}

void TestAppearanceLoader() {
    {
        AppearanceLoader loader;
        CHECK(!loader.busy() && !loader.Collect());
        std::atomic<bool> release{false};
        const uint64_t first = loader.Start([&release] {
            while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return AppearancePrepared{nullptr, true, {}};
        });
        CHECK(first != 0 && loader.busy());
        CHECK(loader.Start([] { return AppearancePrepared{}; }) == 0); // no duplicate job
        CHECK(!loader.Collect());                                       // not finished yet
        release = true;
        const auto done = WaitForJob(loader);
        CHECK(done && done->first == first && done->second.ok && !loader.busy());
        CHECK(!loader.Collect()); // a result is handed over once

        const uint64_t second = loader.Start([]() -> AppearancePrepared { throw std::runtime_error("broken atlas"); });
        const auto failed = WaitForJob(loader);
        CHECK(second > first && failed && !failed->second.ok && failed->second.error == "broken atlas" && !failed->second.art);
    }
    // Missing game files fail the preparation with a reason instead of hanging.
    AppearanceLoader loader;
    const AppearanceRequest missing{CharacterArtSources{}, CharacterClass::kAmazon, 2, CustomLook{}};
    CHECK(loader.Start([missing] { return PrepareAppearance(missing); }) != 0);
    const auto done = WaitForJob(loader);
    CHECK(done && !done->second.ok && !done->second.error.empty());

    // The loader never outlives its job: destroying it waits for the worker.
    std::atomic<bool> finished{false};
    {
        AppearanceLoader short_lived;
        short_lived.Start([&finished] {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            finished = true;
            return AppearancePrepared{};
        });
    }
    CHECK(finished.load());
}

void TestAppearancePrepare(const fs::path& base, const fs::path& source_dir) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    std::error_code ec;
    if (!fs::is_regular_file(app0 / "DRACRO.CPK", ec)) {
        std::printf("installed game not present, skipping the appearance preparation check\n");
        return;
    }
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = base / "prepare_cache";
    CharacterArt ui_art(sources);
    CHECK(!ui_art.Ready(CharacterClass::kSorceress, 2));
    CustomLook hidden{true, 2, {}};
    hidden.SetPartHidden("hat", true);
    AppearanceLoader loader;
    const AppearanceRequest request{ui_art.sources(), CharacterClass::kSorceress, 2, hidden};
    CHECK(loader.Start([request] { return PrepareAppearance(request); }) != 0);
    auto done = WaitForJob(loader, std::chrono::minutes(2));
    CHECK(done && done->second.ok && done->second.art);
    if (!done || !done->second.art) return;
    ui_art.Adopt(std::move(*done->second.art), CharacterClass::kSorceress);
    CHECK(ui_art.Ready(CharacterClass::kSorceress, 2)); // the page opens without reading the game files again

    CharacterArt fresh(sources);
    CHECK(ui_art.Preview(CharacterClass::kSorceress, 2)->rgba == fresh.Preview(CharacterClass::kSorceress, 2)->rgba);
    CHECK(ui_art.CustomPreview(CharacterClass::kSorceress, 2, hidden)->rgba ==
          fresh.CustomPreview(CharacterClass::kSorceress, 2, hidden)->rgba);
    const CustomLook shown = EditableLook(std::nullopt, 2); // zero overrides are the native preset
    CHECK(ui_art.CustomPreview(CharacterClass::kSorceress, 2, shown)->rgba == fresh.Preview(CharacterClass::kSorceress, 2)->rgba);
    CHECK(ui_art.Regions(CharacterClass::kSorceress));
    // Another colour of the adopted class still renders on demand.
    CHECK(ui_art.Preview(CharacterClass::kSorceress, 0)->rgba == fresh.Preview(CharacterClass::kSorceress, 0)->rgba);
    // The second visit is the cached fast path.
    CHECK(ui_art.Ready(CharacterClass::kSorceress, 2) && ui_art.Ready(CharacterClass::kSorceress, 0));
}

void TestAppearanceUx() {
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const std::string header = ReadSource("launcher/editor_page.h");
    CHECK(!page.empty() && !header.empty());

    // No tabs: the page is one flow and a finished save load is adopted before anything is drawn.
    const std::string draw = FunctionBody(page, "void EditorPage::Draw(");
    CHECK(draw.find("Segmented(\"##editor_section\"") == std::string::npos && draw.find("Tr(\"Appearance\")") == std::string::npos);
    CHECK(draw.find("CollectAppearanceLoad();") < draw.find("DrawChanges(ui);") && draw.find("DrawCharacter(ui);") != std::string::npos);
    CHECK(draw.find("CollectSaveLoad") == std::string::npos);
    CHECK(draw.find("CollectAppearanceLoad();") < draw.find("DrawChanges(ui);"));

    // Character Editor: one way into Appearance, in the summary row at the right, after the portrait and text.
    const std::string editor = FunctionBody(page, "void EditorPage::DrawCharacterEditor(");
    // The only other request is Retry, shown after a failed load.
    CHECK(Count(page, "Tr(\"Edit Appearance\")") == 1 && Count(page, "RequestAppearance();") == 2);
    CHECK(editor.find("if (appearance_failed_) {") < editor.find("if (ImGui::Button(Tr(\"Retry\"))) {\n            RequestAppearance();"));
    CHECK(editor.find("TitleWithButton(ui, Tr(\"Character Editor\"), Tr(\"Back to Characters\"), ButtonIcon::kBack)") < editor.find("DrawArt("));
    CHECK(editor.find("DrawArt(") < editor.find("Tr(\"Edit Appearance\")"));
    CHECK(editor.find("LayoutCharacterSummary(") < editor.find("Tr(\"Edit Appearance\")"));
    CHECK(editor.find("Tr(\"Appearance\")") == std::string::npos && editor.find("nav_.RequestAppearance") == std::string::npos);
    CHECK(editor.find("Tr(\"Unable to load appearance\")") != std::string::npos);

    // Loading: the click only records the request; the work starts after the loading frame is drawn.
    const std::string request = FunctionBody(page, "void EditorPage::RequestAppearance(");
    CHECK(request.find("nav_.RequestAppearance()") != std::string::npos && request.find("appearance_loader_") == std::string::npos);
    CHECK(request.find("selected_character_") != std::string::npos && request.find("save->save0_path") != std::string::npos);
    const std::string loading = FunctionBody(page, "void EditorPage::DrawAppearanceLoading(");
    CHECK(loading.find("DrawLoadingView(ui, \"Loading appearance...\");") < loading.find("AdvanceAppearanceLoad();"));
    const std::string loading_view_source = ReadSource("launcher/loading_view.h");
    CHECK(loading_view_source.find("Tr(english_text)") < loading_view_source.find("PathArcTo(") && loading_view_source.find("GetTime()") != std::string::npos &&
          loading_view_source.find("OpenPopup") == std::string::npos);
    CHECK(Count(page, "AdvanceAppearanceLoad();") == 1);
    const std::string advance = FunctionBody(page, "void EditorPage::AdvanceAppearanceLoad(");
    CHECK(advance.find("art_->Ready(") < advance.find("appearance_loader_.Start("));
    CHECK(advance.find("AppearanceJobCurrent()") != std::string::npos && advance.find("serial != 0") != std::string::npos);
    const std::string collect = FunctionBody(page, "void EditorPage::CollectAppearanceLoad(");
    CHECK(collect.find("art_->Adopt(") < collect.find("nav_.FinishAppearance(true)"));
    // A failed load, the loading timeout and Cancel all end through FailAppearance.
    const std::string fail = FunctionBody(page, "void EditorPage::FailAppearance(");
    CHECK(collect.find("FailAppearance(prepared.error);") > collect.find("nav_.FinishAppearance(true)"));
    CHECK(fail.find("nav_.FinishAppearance(false);") != std::string::npos && fail.find("appearance_failed_ = true;") != std::string::npos);
    CHECK(fail.find("Editor: appearance could not be loaded: ") != std::string::npos && fail.find("appearance_job_.reset();") != std::string::npos);
    CHECK(loading.find("FailAppearance(\"the character art was not ready after ") != std::string::npos &&
          loading.find("FailAppearance(\"cancelled\");") != std::string::npos);
    for (const std::string& body : {request, loading, advance, collect, editor}) {
        CHECK(body.find("ApplyAll") == std::string::npos && body.find("ApplyChanges") == std::string::npos &&
              body.find("SetLook(") == std::string::npos && body.find(".Save()") == std::string::npos &&
              body.find("->Save()") == std::string::npos);
    }
    CHECK(header.find("AppearanceLoader appearance_loader_;\n};") != std::string::npos); // last member, joined first
    // Nothing sleeps to show the state, and the worker side never touches Dear ImGui.
    const std::string loader_source = ReadSource("launcher/appearance_loader.cpp") + ReadSource("launcher/appearance_loader.h");
    for (const std::string& text : {page, loader_source}) {
        CHECK(text.find("sleep_for") == std::string::npos && text.find("Sleep(") == std::string::npos);
    }
    CHECK(loader_source.find("ImGui") == std::string::npos && loader_source.find("imgui") == std::string::npos);
    CHECK(loader_source.find("detach") == std::string::npos && loader_source.find("worker_.join()") != std::string::npos);
    const std::string art = ReadSource("launcher/character_art.cpp");
    CHECK(art.find("imgui") == std::string::npos && art.find("ImGui") == std::string::npos);

    // Appearance: one custom editor; identity on top of the controls; fixed control order.
    const std::string appearance_view = FunctionBody(page, "void EditorPage::DrawAppearance(");
    for (const char* dead : {"Current Color", "Saved Color", "is_custom", "Tr(\"Custom\")", "Choose Custom", "kNativeColorCount",
                             "TextUnformatted(character.name", "TextUnformatted(Tr(ClassName("}) {
        CHECK(appearance_view.find(dead) == std::string::npos);
    }
    CHECK(Count(page, "Tr(\"Color\")") == 1 && FunctionBody(page, "std::string EditorPage::ColorName(").find("Tr(\"Color\")") != std::string::npos);
    CHECK(page.find("Current Color") == std::string::npos);
    CHECK(appearance_view.find("DrawIdentity(ui, ImGui::GetCursorScreenPos(), identity, integrity)") <
          appearance_view.find("DrawCustom(ui, character, look);"));
    const std::string identity = FunctionBody(page, "void EditorPage::DrawIdentity(");
    CHECK(identity.find("ui.fonts().semibold") < identity.find("identity.name") && identity.find("identity.parts") != std::string::npos);
    const std::string custom = FunctionBody(page, "void EditorPage::DrawCustom(");
    const size_t base_color = custom.find("DrawBaseColor(");
    const size_t part = custom.find("Tr(\"Selected Part\")");
    const size_t color = custom.find("Tr(\"Part Color\")");
    const size_t visibility = custom.find("PartVisibilityLabel(Tr(\"Part Visibility\"), Tr(std::string(part->label).c_str()))");
    const size_t reset = custom.find("DrawResetCustom(");
    CHECK(base_color < part && part < color && color < visibility && visibility < reset && reset != std::string::npos);
    CHECK(custom.find("Headgear") == std::string::npos && page.find("Headgear") == std::string::npos);
    CHECK(custom.find("ui.Row(visibility_label.c_str()") != std::string::npos);
    const std::string base = FunctionBody(page, "void EditorPage::DrawBaseColor(");
    CHECK(base.find("Tr(\"Base Color\")") != std::string::npos && base.find("preset < kNativeColorCount") != std::string::npos && kNativeColorCount == 5);
    CHECK(base.find("ColorName(character.klass, preset)") != std::string::npos && base.find("look.base = uint8_t(preset);") != std::string::npos);
    const std::string reset_body = FunctionBody(page, "void EditorPage::DrawResetCustom(");
    CHECK(reset_body.find("BeginDisabled(look.OverrideCount() == 0)") != std::string::npos && reset_body.find("ResetOverrides()") != std::string::npos);
    const std::string current = FunctionBody(page, "CustomLook EditorPage::CurrentLook(");
    CHECK(current.find("EditableLook(") != std::string::npos);
    CHECK(FunctionBody(page, "void EditorPage::SetLook(").find("StorableLook(look)") != std::string::npos);

    // Picker: a thin border in the launcher's panel colour, same size and placement, same OK / Cancel rules.
    const std::string picker = FunctionBody(page, "void EditorPage::DrawColorPicker(");
    CHECK(picker.find("PushStyleVar(ImGuiStyleVar_PopupBorderSize, std::max(1.0f, scale))") < picker.find("BeginPopup(\"##color_picker\")"));
    CHECK(picker.find("PushStyleColor(ImGuiCol_Border, ui.theme().border_panel)") < picker.find("BeginPopup(\"##color_picker\")"));
    CHECK(picker.find("theme().accent)") == std::string::npos && picker.find("warn_dot") == std::string::npos);
    CHECK(picker.find("kPickerWidth * scale") != std::string::npos && picker.find("preview_right_") != std::string::npos);
    CHECK(kPickerWidth == 400.0f && kPickerHeight == 400.0f);
    // OK and Cancel sit in the column under Current / Original, so the popup has no button row of its own.
    CHECK(picker.find("ImVec2 button(") == std::string::npos && picker.find("ImGui::SameLine(picker_max.x") != std::string::npos);
    CHECK(picker.find("ColorPicker4(") < picker.find("ImGui::SameLine(picker_max.x") && picker.find("ImGui::SameLine(picker_max.x") < picker.find("Tr(\"OK\")"));
    CHECK(picker.find("Tr(\"OK\")") < picker.find("Tr(\"Cancel\")") && Count(picker, "SameLine(") == 1);
    CHECK(picker.find("const float column = 3.0f * ImGui::GetFrameHeight();") != std::string::npos); // the width of the swatches
    CHECK(picker.find("ui.AccentButton(Tr(\"OK\"), ImVec2(column, 0.0f))") != std::string::npos);
    CHECK(picker.find("ImGui::Button(Tr(\"Cancel\"), ImVec2(column, 0.0f))") != std::string::npos);
    CHECK(picker.find("ImGui::EndGroup();") < picker.find("ResolvePicker("));
    CHECK(picker.find("RestoreLook(pick_.before)") != std::string::npos && picker.find("ImGuiKey_Escape") != std::string::npos);

    // Reset Custom: the confirmation is the same row, with its buttons in the control column.
    const std::string normal = reset_body.substr(0, reset_body.find("ui.Row(Tr(\"Reset Custom\"), Tr(\"Remove every"));
    const std::string confirm = reset_body.substr(normal.size());
    CHECK(Count(normal, "ButtonRow(Tr(\"Reset Custom\"), Tr(\"Removes every custom change") == 1);
    CHECK(confirm.find("ui.Row(Tr(\"Reset Custom\"), Tr(\"Remove every custom change of this character?\"))") == 0);
    CHECK(confirm.find("TextUnformatted") == std::string::npos && confirm.find("AlignTextToFramePadding") == std::string::npos);
    CHECK(confirm.find("ui.Row(") < confirm.find("Tr(\"Remove changes\")") && confirm.find("Tr(\"Remove changes\")") < confirm.find("Tr(\"Keep changes\")"));
    CHECK(confirm.find("ui.EndRows();") > confirm.find("Tr(\"Keep changes\")"));
    CHECK(confirm.find("ImGuiCol_Button, ui.theme().warn") != std::string::npos && confirm.find("PopStyleColor(3)") < confirm.find("Tr(\"Keep changes\")"));
    CHECK(confirm.find("ImVec2(half, 0.0f)") != std::string::npos && confirm.find("ImVec2(-FLT_MIN, 0.0f)") != std::string::npos);
    CHECK(confirm.find("OverrideCount") == std::string::npos && Count(reset_body, "ui.EndRows();") == 2);
    CHECK(Count(reset_body, "ui.Row(") + Count(reset_body, "ButtonRow(") == 2); // one row in either state
    CHECK(reset_body.find("ImGui::OpenPopup") == std::string::npos && reset_body.find("BeginPopupModal") == std::string::npos);
    CHECK(ResolvePicker(false, false, false, false, false) == PickerOutcome::kCommit); // a click outside keeps the colour
    CHECK(ResolvePicker(true, false, false, true, false) == PickerOutcome::kCommit && ResolvePicker(true, false, false, false, true) == PickerOutcome::kCancel);
#endif
}

struct PartRender {
    CharacterArt& art;
    CharacterClass klass;
    const Mbs& select;
    uint32_t IdAt(const SpriteImage& image, size_t p) const {
        return image.layer[p] == kNoLayer ? 0xFFFFFFFFu : select.layers[image.layer[p]].id;
    }
    bool Visible(const SpriteImage& image, size_t p) const { return image.layer[p] != kNoLayer && image.rgba[p * 4 + 3] >= 64; }
    const CustomPart* PartOf(const SpriteImage& image, size_t p) const {
        return art.PartAt(klass, image, int(p % size_t(image.width)), int(p / size_t(image.width)));
    }
    static int Delta(const SpriteImage& a, const SpriteImage& b, size_t p) {
        int delta = 0;
        for (int c = 0; c < 4; ++c) delta = std::max(delta, std::abs(int(a.rgba[p * 4 + c]) - int(b.rgba[p * 4 + c])));
        return delta;
    }
};

// What a part change does to the preview: how many pixels move, and how many of them are away from the part.
struct PartChange {
    size_t changed = 0, outside = 0, part_pixels = 0, part_changed = 0, alpha_changed = 0;
};
// `outside` counts changed pixels more than two pixels from the part: its filtered rim is the part's own edge.
PartChange Compare(const PartRender& r, const SpriteImage& native, const SpriteImage& after, const CustomPart* part) {
    PartChange result;
    std::vector<uint8_t> mine(native.layer.size(), 0);
    for (size_t p = 0; p < native.layer.size(); ++p) mine[p] = r.PartOf(native, p) == part;
    const auto near_part = [&](size_t p) {
        const int x = int(p % size_t(native.width)), y = int(p / size_t(native.width));
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                const int nx = x + dx, ny = y + dy;
                if (nx >= 0 && ny >= 0 && nx < native.width && ny < native.height && mine[size_t(ny) * size_t(native.width) + size_t(nx)]) return true;
            }
        }
        return false;
    };
    for (size_t p = 0; p < native.layer.size(); ++p) {
        const int delta = PartRender::Delta(native, after, p);
        result.part_pixels += mine[p];
        result.part_changed += mine[p] && delta > 1;
        result.changed += delta > 1;
        result.outside += delta > 1 && !mine[p] && !near_part(p);
        result.alpha_changed += std::abs(int(native.rgba[p * 4 + 3]) - int(after.rgba[p * 4 + 3])) > 8;
    }
    return result;
}

std::optional<Mbs> SelectModel(CpkArchive& cpk, CharacterClass klass) {
    std::string upper(ClassName(klass));
    for (char& c : upper) c = char(std::toupper(static_cast<unsigned char>(c)));
    return ParseMbs(cpk.Read(*cpk.Find("PLAYER/" + upper + "00_SELECT.MBS")));
}

// Pixels of the native preview, by the id of the piece that draws them, that a changed preview moved or removed.
struct PieceDamage {
    size_t pixels = 0, moved = 0, removed = 0, created = 0;
};
template <typename Select>
PieceDamage Damage(const PartRender& r, const SpriteImage& native, const SpriteImage& after, Select selected) {
    PieceDamage damage;
    for (size_t p = 0; p < native.layer.size(); ++p) {
        const int a = native.rgba[p * 4 + 3], b = after.rgba[p * 4 + 3];
        damage.created += b > a + 8;
        if (!r.Visible(native, p) || !selected(r.IdAt(native, p), p)) continue;
        ++damage.pixels;
        damage.moved += PartRender::Delta(native, after, p) > 24;
        damage.removed += b + 8 < a;
    }
    return damage;
}

CustomLook Painted(int color, std::initializer_list<const char*> keys, Rgb value = {0, 230, 255}) {
    CustomLook look{true, uint8_t(color), {}};
    for (const char* key : keys) look.SetPartColor(key, value);
    return look;
}

CustomLook Hidden(int color, std::initializer_list<const char*> keys) {
    CustomLook look{true, uint8_t(color), {}};
    for (const char* key : keys) look.SetPartHidden(key, true);
    return look;
}

void TestPartMappingTables() {
    const auto keys_of = [](CharacterClass klass) {
        std::vector<std::string> keys;
        for (const CustomPart& part : CustomPartsOf(klass)) keys.emplace_back(part.key);
        return keys;
    };
    CHECK((keys_of(CharacterClass::kAmazon) == std::vector<std::string>{"hair", "skin", "tattoo", "eye", "feather", "armor", "bikini", "axe"}));
    CHECK((keys_of(CharacterClass::kSorceress) == std::vector<std::string>{"hair", "skin", "eye", "dress", "bodice", "lace", "frills", "hat",
                                                                           "hat_band", "boots", "accessories", "staff"}));
    CHECK((keys_of(CharacterClass::kFighter) ==
           std::vector<std::string>{"armor", "trim", "leather", "eye", "crest", "crest_accent", "horns", "helmet", "face", "sword",
                                    "shield", "shield_accent"}));
    const CustomPart* tattoo = FindCustomPart(CharacterClass::kAmazon, "tattoo");
    const CustomPart* eye = FindCustomPart(CharacterClass::kAmazon, "eye");
    const CustomPart* feather = FindCustomPart(CharacterClass::kAmazon, "feather");
    const CustomPart* skin = FindCustomPart(CharacterClass::kAmazon, "skin");
    const CustomPart* hair = FindCustomPart(CharacterClass::kAmazon, "hair");
    CHECK(tattoo && eye && feather && skin && hair);
    if (!tattoo || !eye || !feather || !skin || !hair) return;
    CHECK(tattoo->label == "Tattoo" && eye->label == "Eye" && feather->label == "Feather");
    CHECK(tattoo->mark == PaintedMark::kTattooInk && eye->mark == PaintedMark::kPainted && eye->piece_regions == uint16_t(1u << 1));
    // Eye and Feather share no region and no piece.
    CHECK(feather->regions == 0 && feather->OwnsPiece(362) && !eye->OwnsPiece(362) && (eye->regions & feather->regions) == 0);
    CHECK(eye->OwnsPiece(41) && eye->OwnsPiece(42) && !feather->OwnsPiece(41) && !hair->OwnsPiece(41));
    // Hair owns hair pieces only: no boot, armour, gauntlet or leg piece, and no region of its own.
    CHECK(hair->regions == 0 && hair->OwnsPiece(211) && hair->OwnsPiece(301) && hair->OwnsPiece(10));
    for (const uint32_t id : {502u, 503u, 504u, 505u, 506u, 521u, 522u, 525u, 526u, 527u, 530u, 531u, 500u, 41u, 362u}) CHECK(!hair->OwnsPiece(id));
    CHECK(skin->OwnsPiece(41) && skin->OwnsPiece(530) && !skin->OwnsPiece(211) && !skin->OwnsPiece(521));
    CHECK(PieceBitOf(CharacterClass::kAmazon, *tattoo) != PieceBitOf(CharacterClass::kAmazon, *skin));
    const CustomPart* armor = FindCustomPart(CharacterClass::kAmazon, "armor");
    CHECK(armor && armor->OwnsPiece(521) && armor->OwnsPiece(503) && !armor->OwnsPiece(211));

    const CustomPart* dress = FindCustomPart(CharacterClass::kSorceress, "dress");
    const CustomPart* bodice = FindCustomPart(CharacterClass::kSorceress, "bodice");
    const CustomPart* boots = FindCustomPart(CharacterClass::kSorceress, "boots");
    CHECK(dress && bodice && boots && dress->label == "Dress" && bodice->label == "Bodice");
    if (!dress || !bodice || !boots) return;
    for (const uint32_t id : {506u, 516u, 526u, 536u, 541u, 548u, 549u, 560u, 659u, 695u}) CHECK(dress->OwnsPiece(id));
    for (const uint32_t id : {1000u, 1012u, 1421u, 80u, 8u, 800u}) CHECK(!dress->OwnsPiece(id));
    CHECK(bodice->OwnsPiece(1012) && bodice->OwnsPiece(1200) && bodice->piece_regions == uint16_t(1u));
    // Issue #107: the riding skirt, the cloth of the moving torso and sleeve pieces, the idle hat and the sliding boots have
    // owners of their own; the sash, bust and hand pieces, outlined in the bodice's region only, do not follow the Bodice.
    for (const uint32_t id : {700u, 707u, 710u, 717u}) CHECK(dress->OwnsPiece(id));
    for (const uint32_t id : {1017u, 1052u, 1093u, 1206u, 1297u, 1301u, 1310u, 1312u, 1332u, 1600u, 1603u}) CHECK(bodice->OwnsPiece(id));
    for (const uint32_t id : {1009u, 1019u, 1024u, 1053u, 1057u, 1212u, 1272u, 1322u, 1400u, 1601u, 1610u, 3000u}) CHECK(!bodice->OwnsPiece(id));
    for (const uint32_t id : {1432u, 1520u, 1529u, 1531u, 1534u}) CHECK(boots->OwnsPiece(id) && !bodice->OwnsPiece(id));
    for (const uint32_t id : {360u, 363u, 368u, 371u, 372u, 373u}) CHECK(feather->OwnsPiece(id) && !hair->OwnsPiece(id) && !armor->OwnsPiece(id));
    for (const uint32_t id : {321u, 325u}) CHECK(hair->OwnsPiece(id) && !feather->OwnsPiece(id));
    const CustomPart* cape = FindCustomPart(CharacterClass::kDwarf, "cape");
    CHECK(cape && cape->OwnsPiece(800) && !cape->OwnsPiece(262) && cape->tone_pieces.empty());
    CHECK(FindCustomPart(CharacterClass::kSorceress, "dress_lining") == nullptr && FindCustomPart(CharacterClass::kSorceress, "skirt_inside") == nullptr);
    const CustomPart* hair_s = FindCustomPart(CharacterClass::kSorceress, "hair");
    CHECK(hair_s && hair_s->OwnsPiece(134) && hair_s->OwnsPiece(18) && hair_s->OwnsPiece(212) && !hair_s->OwnsPiece(1) && !hair_s->OwnsPiece(80));
    const std::span<const uint32_t> hat = FindCustomPart(CharacterClass::kSorceress, "hat")->pieces;
    for (const uint32_t id : {80u, 81u, 89u, 91u, 92u, 99u, 66u, 70u, 1610u, 1616u}) CHECK(std::find(hat.begin(), hat.end(), id) != hat.end());
    for (const uint32_t id : {1u, 8u, 78u, 79u, 100u, 500u}) CHECK(std::find(hat.begin(), hat.end(), id) == hat.end());

    // A piece shared by parts is split by texel: at most one part takes all of it, the others take regions or a mark,
    // and two region-limited parts never take the same region of it.
    for (const CharacterClass klass : kCharacterClasses) {
        uint16_t used = 0;
        std::set<std::string_view> keys;
        for (const CustomPart& part : CustomPartsOf(klass)) {
            CHECK(keys.insert(part.key).second && part.key != "headgear" && !part.label.empty());
            for (const char* vague : {"Part ", "Extra", "Unknown", "Residual", "Region"}) CHECK(part.label.find(vague) == std::string_view::npos);
            const uint16_t bit = PieceBitOf(klass, part);
            CHECK(bit == 0 || (used & bit) == 0);
            CHECK(!part.HasPieces() || bit != 0); // every piece part has a bit of the plane
            used |= bit;
        }
        const std::span<const CustomPart> parts = CustomPartsOf(klass);
        for (uint32_t id = 0; id < 1700; ++id) {
            std::vector<const CustomPart*> owners;
            for (const CustomPart& part : parts) {
                if (part.OwnsPiece(id)) owners.push_back(&part);
            }
            size_t whole = 0;
            for (size_t i = 0; i < owners.size(); ++i) {
                whole += !owners[i]->piece_regions && owners[i]->mark == PaintedMark::kNone;
                for (size_t j = i + 1; j < owners.size(); ++j) {
                    if (owners[i]->mark != PaintedMark::kNone || owners[j]->mark != PaintedMark::kNone) continue;
                    CHECK((owners[i]->piece_regions & owners[j]->piece_regions) == 0);
                }
            }
            CHECK(whole <= 1);
        }
    }
    for (const auto& [klass, owner] : {std::pair{CharacterClass::kAmazon, "feather"}, {CharacterClass::kSorceress, "hat"}}) {
        for (const uint32_t id : FindCustomPart(klass, owner)->pieces) {
            for (const CustomPart& part : CustomPartsOf(klass)) CHECK(!part.OwnsPiece(id) || part.key == owner);
        }
    }
    CHECK(TattooInk({160, 90, 50, 255}, {120, 50, 90, 255}, kTattooInkCore));
    CHECK(!TattooInk({200, 120, 70, 255}, {205, 125, 78, 255}, kTattooInkEdge));
    CHECK(!TattooInk({160, 90, 50, 0}, {120, 50, 90, 255}, kTattooInkCore));
    CHECK(kTattooInkEdge < kTattooInkCore);

    // Obsolete fragment parts are gone from the page and from both languages.
    const std::string portuguese = ReadSource("launcher/localization/pt_br_ui_text.cpp");
    for (const std::string& text : {ReadSource("launcher/appearance_custom.cpp"), ReadSource("launcher/editor_page.cpp"), portuguese}) {
        for (const char* dead : {"Dress Lining", "Skirt Inside", "dress_lining", "skirt_inside", "Hat & Corset"}) CHECK(text.find(dead) == std::string::npos);
    }
    for (const char* text : {"\nBodice\t", "\nEye\t", "\nTattoo\t", "\nDress\t", "\nHat\t", "\nEyes\t", "\nBust Lace\t",
                             "\nSleeve Frills\t", "\nEngraved Trim\t", "\nCrest\t", "\nSword\t", "\nShield\t", "\nAxe\t",
                             "\nBow\t", "\nHammers\t", "\nStaff\t", "\nRandom\t", "\nAll Colors Random\t", "\nBeard\t",
                             "\nCape\t", "\nHelmet\t", "\nWrist Guards\t", "\nBelt\t", "\nTrousers\t", "\nPendant\t", "\nCollar\t", "\nShorts\t",
                             "\nQuiver\t", "\nArrows\t", "\nLaces & Trim\t"}) {
        CHECK(portuguese.find(text) != std::string::npos);
    }
    for (const CharacterClass klass : kCharacterClasses) {
        for (const CustomPart& part : CustomPartsOf(klass)) CHECK(portuguese.find("\n" + std::string(part.label) + "\t") != std::string::npos);
    }
}

void TestPartCacheVersion(const fs::path& base, const fs::path& source_dir) {
    CHECK(kPieceCacheVersion == "pieces-25" && kRegionCacheVersion == "regions-2");
    const std::string part_source = ReadSource("launcher/appearance_custom.cpp") + ReadSource("launcher/appearance_custom.h");
    for (const char* old : {"pieces-3", "pieces-4", "pieces-5", "pieces-6", "pieces-7", "pieces-8", "pieces-9\"", "pieces-10", "pieces-11", "pieces-12", "pieces-13", "pieces-14", "pieces-15", "pieces-16", "pieces-17", "pieces-18", "pieces-19", "pieces-20", "pieces-21", "pieces-22", "pieces-23", "pieces-24", "regions-1"}) {
        CHECK(part_source.find(old) == std::string::npos);
    }
    // A 16-bit plane round-trips, and a plane of another key or size is refused.
    const std::vector<uint16_t> plane = {0, 0, 0x0101, 0x0200, 0x0200, 0x8001, 0, 0};
    const std::vector<uint8_t> stored = SerializePiecePlane(4, 2, plane, "id|pieces-5");
    CHECK(ParsePiecePlane(stored, "id|pieces-5", 4, 2) == std::optional<std::vector<uint16_t>>(plane));
    CHECK(!ParsePiecePlane(stored, "id|pieces-9", 4, 2) && !ParsePiecePlane(stored, "id|pieces-5", 2, 4));
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    std::error_code ec;
    if (!fs::is_regular_file(app0 / "DRACRO.CPK", ec)) return;
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = base / "stale_cache";
    fs::remove_all(sources.cache_dir);
    std::vector<uint16_t> fresh;
    std::vector<uint8_t> fresh_regions;
    {
        CharacterArt art(sources);
        const std::vector<RegionMap>* maps = art.Regions(CharacterClass::kAmazon);
        CHECK(maps != nullptr && !maps->empty() && !maps->front().pieces.empty());
        if (maps) fresh = maps->front().pieces, fresh_regions = maps->front().region;
    }
    // Old pieces-4 and regions-1 files holding wrong data are not read back; the new ones replace them.
    const auto age = [](const fs::path& file, const std::string& key, const std::string& old) {
        std::vector<uint8_t> bytes;
        CHECK(ReadBytes(file, bytes));
        const auto at = std::search(bytes.begin(), bytes.end(), key.begin(), key.end());
        CHECK(at != bytes.end() && bytes.size() > 12);
        if (at == bytes.end() || bytes.size() <= 12) return;
        bytes[12] = uint8_t(bytes[12] + old.size() - key.size()); // the stored key's length
        const auto from = bytes.erase(at, at + std::ptrdiff_t(key.size()));
        bytes.insert(from, old.begin(), old.end());
        std::fill(bytes.end() - std::min<size_t>(bytes.size() / 2, 400), bytes.end(), uint8_t(0));
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    const fs::path pieces_file = sources.cache_dir / "pieces_Amazon_0.bin";
    const fs::path regions_file = sources.cache_dir / "regions_Amazon_0.bin";
    age(pieces_file, "|Amazon|pieces-25", "|Amazon|pieces-24");
    age(regions_file, "|Amazon|regions-2", "|Amazon|regions-1");
    {
        CharacterArt rebuilt(sources);
        const std::vector<RegionMap>* maps = rebuilt.Regions(CharacterClass::kAmazon);
        CHECK(maps != nullptr && maps->front().pieces == fresh && maps->front().region == fresh_regions);
    }
    for (const auto& [file, key] : {std::pair{pieces_file, std::string("|Amazon|pieces-25")}, std::pair{regions_file, std::string("|Amazon|regions-2")}}) {
        std::vector<uint8_t> renewed;
        CHECK(ReadBytes(file, renewed));
        CHECK(std::search(renewed.begin(), renewed.end(), key.begin(), key.end()) != renewed.end());
    }
    CharacterArt cached(sources);
    CHECK(cached.Regions(CharacterClass::kAmazon) && cached.Regions(CharacterClass::kAmazon)->front().pieces == fresh);
}

// Small detached blobs of drawn pixels: a hidden part must not leave any behind.
size_t Islands(const SpriteImage& image, size_t below = 400) {
    std::vector<uint8_t> seen(image.layer.size(), 0);
    size_t islands = 0;
    for (size_t start = 0; start < seen.size(); ++start) {
        if (seen[start] || image.rgba[start * 4 + 3] < 6) continue;
        std::vector<size_t> stack{start};
        seen[start] = 1;
        size_t size = 0;
        while (!stack.empty()) {
            const size_t p = stack.back();
            stack.pop_back();
            ++size;
            const int x = int(p % size_t(image.width)), y = int(p / size_t(image.width));
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= image.width || ny >= image.height) continue;
                    const size_t q = size_t(ny) * size_t(image.width) + size_t(nx);
                    if (seen[q] || image.rgba[q * 4 + 3] < 6) continue;
                    seen[q] = 1;
                    stack.push_back(q);
                }
            }
        }
        islands += size < below;
    }
    return islands;
}

void TestAmazonParts(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kAmazon;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const PartRender r{art, klass, *select};
    const CustomPart* hair = FindCustomPart(klass, "hair");
    const CustomPart* skin = FindCustomPart(klass, "skin");
    const CustomPart* tattoo = FindCustomPart(klass, "tattoo");
    const CustomPart* eye = FindCustomPart(klass, "eye");
    const CustomPart* feather = FindCustomPart(klass, "feather");
    const CustomPart* armor = FindCustomPart(klass, "armor");
    std::vector<FtxSurface> presets;
    for (int c = 0; c < kNativeColorCount; ++c) presets.push_back(*ReadFtxSurface(cpk.Read(*cpk.Find(AtlasName(klass, c))), 0));
    const auto is_hair = [&](uint32_t id, size_t) { return id == 201 || id == 211 || id == 221; };
    // Hair painted onto other pieces: the strand behind the neck and the hair on the head.
    const auto hair_painted_on = [&](uint32_t id) {
        return id == 320 || std::find(hair->tone_pieces.begin(), hair->tone_pieces.end(), id) != hair->tone_pieces.end();
    };
    const auto is_feather = [&](uint32_t id, size_t) { return id == 362; };
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        const auto part_pixels = [&](const CustomPart* part) {
            return [&r, &native, part](uint32_t, size_t p) { return r.PartOf(native, p) == part; };
        };
        const PieceDamage hair_all = Damage(r, native, native, is_hair);
        CHECK(hair_all.pixels > 5000);
        size_t hair_elsewhere = 0, armor_as_hair = 0, feather_pixels = 0, eye_pixels = 0, tattoo_pixels = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (!r.Visible(native, p)) continue;
            const CustomPart* part = r.PartOf(native, p);
            const uint32_t id = r.IdAt(native, p);
            hair_elsewhere += is_hair(id, p) && part != hair;
            armor_as_hair += part == hair && !is_hair(id, p) && !hair_painted_on(id);
            feather_pixels += part == feather;
            eye_pixels += part == eye;
            tattoo_pixels += part == tattoo;
        }
        CHECK(hair_elsewhere * 100 <= hair_all.pixels && armor_as_hair * 100 <= hair_all.pixels);
        CHECK(feather_pixels > 600 && eye_pixels >= 10 && eye_pixels < 200 && tattoo_pixels > 2500);

        // Hair: recolour and hiding reach hair only; boots, armour and gauntlets keep every pixel.
        const SpriteImage hair_cyan = *art.CustomPreview(klass, color, Painted(color, {"hair"}));
        const PieceDamage hair_armor_c = Damage(r, native, hair_cyan, part_pixels(armor));
        CHECK(hair_armor_c.pixels > 6000 && hair_armor_c.moved * 100 <= hair_armor_c.pixels * 2);
        CHECK(Damage(r, native, hair_cyan, is_hair).moved * 100 >= hair_all.pixels * 95);
        const SpriteImage bald = *art.CustomPreview(klass, color, Hidden(color, {"hair"}));
        const PieceDamage hair_gone = Damage(r, native, bald, is_hair);
        CHECK(hair_gone.moved * 100 >= hair_gone.pixels * 94);
        size_t hair_visible = 0;
        for (size_t p = 0; p < bald.layer.size(); ++p) hair_visible += r.Visible(bald, p) && (is_hair(r.IdAt(bald, p), p) || r.PartOf(bald, p) == hair);
        CHECK(hair_visible == 0);
        const PieceDamage armor_kept = Damage(r, native, bald, part_pixels(armor));
        CHECK(armor_kept.pixels > 6000 && armor_kept.removed * 100 <= armor_kept.pixels && armor_kept.moved * 100 <= armor_kept.pixels * 2);
        // The feather's soft edge lies over hair on the head, which goes.
        const PieceDamage feather_kept = Damage(r, native, bald, is_feather);
        CHECK(feather_kept.removed * 100 <= feather_kept.pixels * 3 && feather_kept.moved * 100 <= feather_kept.pixels * 3);
        // The legs stay too: no pixel of a skin piece outside the hair's reach is removed.
        size_t leg_removed = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            const uint32_t id = r.IdAt(native, p);
            leg_removed += r.Visible(native, p) && (id == 527 || id == 531 || id == 530) && bald.rgba[p * 4 + 3] + 8 < native.rgba[p * 4 + 3];
        }
        CHECK(leg_removed == 0);

        // Skin: only skin changes; hair, feather, eye, boots, armour, clothing and tattoo keep their pixels.
        const SpriteImage skin_green = *art.CustomPreview(klass, color, Painted(color, {"skin"}, {60, 220, 90}));
        CHECK(Compare(r, native, skin_green, skin).part_changed * 100 >= Compare(r, native, skin_green, skin).part_pixels * 95);
        // A part's core is where it and its four neighbours agree: the rim blends with whatever lies next to it.
        const auto core_of = [&](const CustomPart* part) {
            return [&r, &native, part](uint32_t, size_t p) {
                const size_t w = size_t(native.width);
                return r.PartOf(native, p) == part && p > w && p + w < native.layer.size() && r.PartOf(native, p - 1) == part &&
                       r.PartOf(native, p + 1) == part && r.PartOf(native, p - w) == part && r.PartOf(native, p + w) == part;
            };
        };
        const auto untouched = [&](auto selected, size_t allowed_per_mille) {
            const PieceDamage d = Damage(r, native, skin_green, selected);
            return d.pixels > 0 && d.moved * 1000 <= d.pixels * allowed_per_mille;
        };
        CHECK(untouched(is_hair, 30) && untouched(is_feather, 30) && untouched(part_pixels(armor), 30));
        CHECK(untouched(core_of(tattoo), 200) && untouched(part_pixels(eye), 30) && untouched(core_of(FindCustomPart(klass, "bikini")), 100));

        // Boots & Gauntlets hidden leave none of the bands' and bracelets' white highlights next to where they were drawn.
        const SpriteImage no_gear = *art.CustomPreview(klass, color, Hidden(color, {"armor"}));
        const auto near_gear = [&](size_t p) {
            const int x = int(p % size_t(native.width)), y = int(p / size_t(native.width));
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    if (x + dx < 0 || y + dy < 0 || x + dx >= native.width || y + dy >= native.height) continue;
                    const size_t q = size_t(y + dy) * size_t(native.width) + size_t(x + dx);
                    if (r.Visible(native, q) && r.PartOf(native, q) == armor) return true;
                }
            }
            return false;
        };
        size_t arm_pixels = 0, white_left = 0;
        std::map<uint32_t, size_t> white_by_piece;
        std::string white_at;
        for (size_t p = 0; p < no_gear.layer.size(); ++p) {
            if (!r.Visible(no_gear, p) || no_gear.texture[p] != 0) continue;
            const uint32_t id = r.IdAt(no_gear, p);
            if ((id != 500 && id != 501 && id != 504) || !near_gear(p)) continue;
            ++arm_pixels;
            // White in every preset: the highlights no preset tints, where warm skin always keeps its hue.
            const int tx = int(no_gear.texel[p] % uint32_t(presets.front().width())), ty = int(no_gear.texel[p] / uint32_t(presets.front().width()));
            bool white = true;
            for (const FtxSurface& preset : presets) {
                const std::array<uint8_t, 4> t = preset.Texel(tx, ty);
                const auto [red, blue] = TexelChroma(t);
                white &= Luma(t[0], t[1], t[2]) >= 150.0f && (std::fabs(red) + std::fabs(blue)) * 100.0f <= 22.0f;
            }
            white_left += white;
            if (white) {
                ++white_by_piece[id];
                if (white_at.size() < 120) white_at += " (" + std::to_string(p % size_t(no_gear.width)) + "," + std::to_string(p / size_t(no_gear.width)) + ")";
            }
        }
        CHECK(arm_pixels > 200);
        CHECK(white_left == 0);
        if (arm_pixels <= 200 || white_left) {
            std::string white_pieces;
            for (const auto& [piece, n] : white_by_piece) white_pieces += " piece " + std::to_string(piece) + ": " + std::to_string(n) + ";";
            std::printf("  Amazon colour %d, armor hidden: arm_pixels %zu (needs > 200), white_left %zu (needs 0);%s at%s\n", color, arm_pixels,
                        white_left, white_pieces.c_str(), white_at.c_str());
        }
        // Skin hidden takes the skin only: the tattoo and the eye painted on it stay while they are shown.
        const SpriteImage no_skin = *art.CustomPreview(klass, color, Hidden(color, {"skin"}));
        const PieceDamage skin_gone = Damage(r, native, no_skin, part_pixels(skin));
        CHECK(skin_gone.pixels > 0 && skin_gone.moved * 100 >= skin_gone.pixels * 97);
        CHECK(Damage(r, native, no_skin, core_of(tattoo)).removed * 100 <= Damage(r, native, no_skin, core_of(tattoo)).pixels * 3);
        CHECK(Damage(r, native, no_skin, is_hair).moved * 100 <= hair_all.pixels * 3);
        CHECK(Damage(r, native, no_skin, is_feather).moved * 100 <= feather_pixels * 2);
        const PieceDamage boots_kept = Damage(r, native, no_skin, [&](uint32_t id, size_t) { return id == 521 || id == 526; });
        CHECK(boots_kept.pixels > 1000 && boots_kept.removed * 100 <= boots_kept.pixels * 3 && boots_kept.moved * 100 <= boots_kept.pixels * 3);
        CHECK(Damage(r, native, no_skin, [](uint32_t, size_t) { return true; }).created == 0);

        // Tattoo: independent of Skin; hiding it clears its own texels, colouring it leaves the skin.
        const PartChange ink = Compare(r, native, *art.CustomPreview(klass, color, Painted(color, {"tattoo"})), tattoo);
        CHECK(ink.part_changed * 10 >= ink.part_pixels * 9 && ink.outside * 10 <= ink.changed && ink.alpha_changed == 0);
        const SpriteImage no_ink = *art.CustomPreview(klass, color, Hidden(color, {"tattoo"}));
        const PieceDamage ink_gone = Damage(r, native, no_ink, core_of(tattoo));
        CHECK(ink_gone.pixels > 0 && ink_gone.moved * 10 >= ink_gone.pixels * 9 && ink_gone.removed * 4 >= ink_gone.pixels * 3);
        CHECK(Damage(r, native, no_ink, core_of(skin)).removed * 100 <= Damage(r, native, no_ink, core_of(skin)).pixels);
        CHECK(FindCustomPart(klass, "tattoo") != FindCustomPart(klass, "skin"));

        // Eye and Feather are independent in colour, visibility and reset.
        const SpriteImage eye_cyan = *art.CustomPreview(klass, color, Painted(color, {"eye"}));
        const SpriteImage feather_pink = *art.CustomPreview(klass, color, Painted(color, {"feather"}, {255, 0, 200}));
        CHECK(Damage(r, native, eye_cyan, part_pixels(eye)).moved * 10 >= eye_pixels * 8);
        CHECK(Damage(r, native, eye_cyan, part_pixels(feather)).moved == 0 && Damage(r, native, eye_cyan, is_hair).moved == 0);
        CHECK(Damage(r, native, feather_pink, part_pixels(feather)).moved * 10 >= feather_pixels * 9);
        CHECK(Damage(r, native, feather_pink, part_pixels(eye)).moved == 0);
        const SpriteImage no_feather = *art.CustomPreview(klass, color, Hidden(color, {"feather"}));
        const SpriteImage no_eye = *art.CustomPreview(klass, color, Hidden(color, {"eye"}));
        CHECK(Damage(r, native, no_feather, part_pixels(feather)).moved * 10 >= feather_pixels * 9);
        CHECK(Damage(r, native, no_feather, part_pixels(eye)).removed == 0 && Damage(r, native, no_feather, part_pixels(eye)).moved == 0);
        CHECK(Damage(r, native, no_eye, part_pixels(feather)).removed == 0 && Damage(r, native, no_eye, part_pixels(feather)).moved == 0);
        CHECK(Damage(r, native, no_eye, part_pixels(eye)).removed * 10 >= eye_pixels * 7); // its own texels cleared
        CustomLook both_colors = Painted(color, {"eye", "feather"});
        both_colors.ResetPart("eye");
        CHECK(both_colors.Find("eye") == nullptr && both_colors.Find("feather") && both_colors.Find("feather")->color);
        const SpriteImage feather_only = *art.CustomPreview(klass, color, both_colors);
        CHECK(Damage(r, native, feather_only, part_pixels(eye)).moved == 0 && Damage(r, native, feather_only, part_pixels(feather)).moved > 0);
        both_colors = Painted(color, {"eye", "feather"});
        both_colors.ResetPart("feather");
        CHECK(both_colors.Find("feather") == nullptr && both_colors.Find("eye") && both_colors.OverrideCount() == 1);

        // Hair hidden leaves no fragment: the strand behind the neck and the hair painted onto the head go with it.
        size_t strand = 0, strand_hair = 0, scalp_hair = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (!r.Visible(native, p)) continue;
            const uint32_t id = r.IdAt(native, p);
            strand += id == 320;
            strand_hair += id == 320 && r.PartOf(native, p) == hair;
            scalp_hair += (id == 1 || id == 41) && r.PartOf(native, p) == hair;
        }
        CHECK(strand > 20 && strand_hair * 10 >= strand * 9 && scalp_hair > 20);
        CHECK(Islands(bald) <= Islands(native));
        // The arm bands and bracelets are Boots & Gauntlets: Skin hidden keeps them, Boots & Gauntlets hidden takes them.
        // The bands are thin, so only their core, away from the skin they blend into.
        const auto bands = [&](uint32_t id, size_t p) { return (id == 500 || id == 501 || id == 504) && core_of(armor)(id, p); };
        const PieceDamage bands_kept = Damage(r, native, no_skin, bands);
        CHECK(bands_kept.pixels > 100 && bands_kept.removed * 100 <= bands_kept.pixels * 3);
        const SpriteImage no_armor = *art.CustomPreview(klass, color, Hidden(color, {"armor"}));
        CHECK(Damage(r, native, no_armor, bands).moved * 100 >= bands_kept.pixels * 95);
        // Hiding the feather takes the feather alone, and Feather Color reaches nothing else.
        CustomLook bare_head{true, uint8_t(color), {}};
        bare_head.SetPartHidden("feather", true);
        const SpriteImage no_headgear = *art.CustomPreview(klass, color, bare_head);
        CHECK(Damage(r, native, no_headgear, part_pixels(feather)).moved * 10 >= feather_pixels * 9);
        for (const CustomPart* other : {hair, skin, eye, armor, tattoo}) {
            const PieceDamage kept = Damage(r, native, no_headgear, part_pixels(other));
            CHECK(kept.pixels > 0 && kept.removed * 100 <= kept.pixels * 2);
            CHECK(Damage(r, native, feather_pink, part_pixels(other)).moved * 100 <= kept.pixels);
        }
    }

    // The in-game atlas: eye and feather texels never change with each other, and a look with no change is native.
    const std::vector<RegionMap>& maps = *art.Regions(klass);
    for (int color = 0; color < kNativeColorCount; ++color) {
        const std::vector<uint8_t> pack = cpk.Read(*cpk.Find(AtlasName(klass, color)));
        CHECK(CustomizeAtlas(pack, maps, klass, EditableLook(std::nullopt, uint8_t(color))) == pack);
        const std::optional<FtxSurface> before = ReadFtxSurface(pack, 0);
        const uint16_t eye_bit = PieceBitOf(klass, *eye), feather_bit = PieceBitOf(klass, *feather);
        const auto texels_changed = [&](const CustomLook& look, uint8_t bit, int region_bit) {
            const std::optional<std::vector<uint8_t>> served = CustomizeAtlas(pack, maps, klass, look);
            CHECK(served.has_value());
            size_t changed = 0, total = 0;
            if (!served) return std::pair<size_t, size_t>{0, 0};
            const std::optional<FtxSurface> after = ReadFtxSurface(*served, 0);
            const RegionMap& map = maps.front();
            for (int y = 0; y < map.height; ++y) {
                for (int x = 0; x < map.width; ++x) {
                    if (!(map.Pieces(x, y) & bit) && !(region_bit && map.At(x, y) == region_bit)) continue;
                    ++total;
                    changed += before->Texel(x, y) != after->Texel(x, y);
                }
            }
            return std::pair<size_t, size_t>{changed, total};
        };
        const auto eye_only = texels_changed(Painted(color, {"eye"}), feather_bit, 0);
        const auto feather_only = texels_changed(Painted(color, {"feather"}, {255, 0, 200}), eye_bit, 0);
        CHECK(eye_only.second > 500 && eye_only.first == 0);       // every feather texel is byte-identical
        CHECK(feather_only.second > 5 && feather_only.first == 0); // every eye texel is byte-identical
        // Shader level, before any BC7 encoding: a part's colour never reaches another part's own texels.
        const auto shader_moves = [&](const CustomLook& look, uint8_t bit) {
            const LookShader shader(klass, look, maps.front(), [&](int x, int y) { return before->Texel(x, y); });
            size_t moved = 0, total = 0;
            for (int y = 0; y < maps.front().height; y += 2) {
                for (int x = 0; x < maps.front().width; x += 2) {
                    if (!(maps.front().Pieces(x, y) & bit)) continue;
                    std::array<uint8_t, 4> texel = before->Texel(x, y);
                    const std::array<uint8_t, 4> native = texel;
                    shader.ApplyAt(x, y, texel);
                    ++total;
                    moved += texel != native;
                }
            }
            return std::pair<size_t, size_t>{moved, total};
        };
        const uint16_t tattoo_bit = PieceBitOf(klass, *tattoo), skin_bit = PieceBitOf(klass, *skin), hair_bit = PieceBitOf(klass, *hair);
        CHECK(shader_moves(Painted(color, {"skin"}, {60, 220, 90}), tattoo_bit).second > 1000 && shader_moves(Painted(color, {"skin"}, {60, 220, 90}), tattoo_bit).first == 0);
        CHECK(shader_moves(Painted(color, {"skin"}, {60, 220, 90}), eye_bit).first == 0 && shader_moves(Painted(color, {"skin"}, {60, 220, 90}), feather_bit).first == 0);
        CHECK(shader_moves(Painted(color, {"hair"}), skin_bit).first == 0 && shader_moves(Painted(color, {"hair"}), tattoo_bit).first == 0);
        CHECK(shader_moves(Painted(color, {"hair"}), PieceBitOf(klass, *armor)).first == 0 && shader_moves(Painted(color, {"hair"}), eye_bit).first == 0);
        CHECK(shader_moves(Painted(color, {"tattoo"}), skin_bit).first == 0 && shader_moves(Painted(color, {"tattoo"}), hair_bit).first == 0);
        CHECK(shader_moves(Painted(color, {"eye"}), feather_bit).first == 0 && shader_moves(Painted(color, {"feather"}), eye_bit).first == 0);
        CHECK(shader_moves(Painted(color, {"tattoo"}), tattoo_bit).first * 10 >= shader_moves(Painted(color, {"tattoo"}), tattoo_bit).second * 9);
        CHECK(texels_changed(Painted(color, {"feather"}, {255, 0, 200}), feather_bit, 0).first * 10 >= eye_only.second * 8);
        CHECK(texels_changed(Painted(color, {"eye"}), eye_bit, 0).first * 10 >= feather_only.second * 8);
    }
}

void TestSorceressParts(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kSorceress;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const PartRender r{art, klass, *select};
    const RegionMap& map = art.Regions(klass)->front();
    const CustomPart* hair = FindCustomPart(klass, "hair");
    const CustomPart* dress = FindCustomPart(klass, "dress");
    const CustomPart* bodice = FindCustomPart(klass, "bodice");
    const CustomPart* hat = FindCustomPart(klass, "hat");
    const CustomPart* boots = FindCustomPart(klass, "boots");
    const auto is_hair = [&](uint32_t id, size_t) { return hair->OwnsPiece(id); };
    const auto is_dress = [&](uint32_t id, size_t) { return dress->OwnsPiece(id); };
    const auto is_boots = [&](uint32_t id, size_t) { return boots->OwnsPiece(id); };
    const auto is_body = [&](uint32_t id, size_t) { return id == 1 || (id >= 1400 && id < 1500 && !boots->OwnsPiece(id)); };
    const std::span<const uint32_t> headgear = hat->pieces;
    const auto is_hat_piece = [&](uint32_t id, size_t) { return std::find(headgear.begin(), headgear.end(), id) != headgear.end(); };
    const auto is_bodice_ink = [&](uint32_t id, size_t p) {
        const SpriteImage& n = *art.Preview(klass, 0);
        return bodice->OwnsPiece(id) && map.At(int(n.texel[p] % uint32_t(map.width)), int(n.texel[p] / uint32_t(map.width))) == 1;
    };
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        const PieceDamage hair_all = Damage(r, native, native, is_hair);
        const PieceDamage dress_all = Damage(r, native, native, is_dress);
        CHECK(hair_all.pixels > 4000 && dress_all.pixels > 12000);

        // Hair: the old floating fragments are gone; hat, face, skin, dress, bodice, staff and boots stay.
        const SpriteImage bald = *art.CustomPreview(klass, color, Hidden(color, {"hair"}));
        size_t hair_left = 0;
        for (size_t p = 0; p < bald.layer.size(); ++p) {
            hair_left += r.Visible(bald, p) && hair->OwnsPiece(r.IdAt(bald, p));
            hair_left += r.Visible(bald, p) && r.PartOf(bald, p) == hair;
        }
        CHECK(hair_left == 0);
        for (const auto& selected : {std::function<bool(uint32_t, size_t)>(is_dress), std::function<bool(uint32_t, size_t)>(is_boots),
                                     std::function<bool(uint32_t, size_t)>(is_body), std::function<bool(uint32_t, size_t)>(is_hat_piece),
                                     std::function<bool(uint32_t, size_t)>([&](uint32_t id, size_t) { return bodice->OwnsPiece(id); }),
                                     std::function<bool(uint32_t, size_t)>([](uint32_t id, size_t) { return id == 5012; })}) {
            const PieceDamage d = Damage(r, native, bald, selected);
            CHECK(d.pixels > 0 && d.removed * 100 <= d.pixels * 3 && d.moved * 100 <= d.pixels * 3);
        }

        // Dress: lining, inner skirt, rear panels and the dark folds are all the one part; nothing of it survives hiding.
        size_t lining = 0, lining_ok = 0, inner = 0, inner_ok = 0, outside_dress = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (!r.Visible(native, p) || native.texture[p] != 0) continue;
            const uint32_t id = r.IdAt(native, p);
            const CustomPart* part = r.PartOf(native, p);
            const int region = map.At(int(native.texel[p] % uint32_t(map.width)), int(native.texel[p] / uint32_t(map.width)));
            lining += id == 548;
            lining_ok += id == 548 && part == dress;
            inner += id == 516 && region == 1;
            inner_ok += id == 516 && region == 1 && part == dress;
            outside_dress += dress->OwnsPiece(id) && part != dress;
        }
        CHECK(lining > 400 && lining_ok == lining && inner > 300 && inner_ok == inner && outside_dress == 0);
        const SpriteImage dress_cyan = *art.CustomPreview(klass, color, Painted(color, {"dress"}));
        const PieceDamage cyan_d = Damage(r, native, dress_cyan, is_dress);
        CHECK(cyan_d.moved * 100 >= cyan_d.pixels * 97);
        for (const auto& selected : {std::function<bool(uint32_t, size_t)>(is_body), std::function<bool(uint32_t, size_t)>(is_boots),
                                     std::function<bool(uint32_t, size_t)>(is_hair)}) {
            const PieceDamage d = Damage(r, native, dress_cyan, selected);
            CHECK(d.pixels > 0 && d.moved * 100 <= d.pixels * 2);
        }
        const SpriteImage no_dress = *art.CustomPreview(klass, color, Hidden(color, {"dress"}));
        const PieceDamage dress_gone = Damage(r, native, no_dress, is_dress);
        CHECK(dress_gone.moved * 1000 >= dress_gone.pixels * 985);
        size_t dress_left = 0;
        for (size_t p = 0; p < no_dress.layer.size(); ++p) dress_left += r.Visible(no_dress, p) && (dress->OwnsPiece(r.IdAt(no_dress, p)) || r.PartOf(no_dress, p) == dress);
        CHECK(dress_left == 0);
        for (const auto& selected : {std::function<bool(uint32_t, size_t)>(is_body), std::function<bool(uint32_t, size_t)>(is_boots),
                                     std::function<bool(uint32_t, size_t)>(is_hair), std::function<bool(uint32_t, size_t)>(is_hat_piece),
                                     std::function<bool(uint32_t, size_t)>([&](uint32_t id, size_t) { return bodice->OwnsPiece(id); })}) {
            const PieceDamage d = Damage(r, native, no_dress, selected);
            CHECK(d.pixels > 0 && d.removed * 100 <= d.pixels && d.moved * 100 <= d.pixels * 3);
        }
        CHECK(Damage(r, native, no_dress, [](uint32_t, size_t) { return true; }).created == 0);

        // Bodice: an existing garment, coloured or removed on its own; nothing is made up in its place.
        size_t bodice_pixels = 0, bodice_ok = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (!r.Visible(native, p) || native.texture[p] != 0 || !is_bodice_ink(r.IdAt(native, p), p)) continue;
            ++bodice_pixels;
            bodice_ok += r.PartOf(native, p) == bodice;
        }
        CHECK(bodice_pixels > 1500 && bodice_ok * 100 >= bodice_pixels * 98);
        const PartChange tint = Compare(r, native, *art.CustomPreview(klass, color, Painted(color, {"bodice"})), bodice);
        CHECK(tint.part_changed * 100 >= tint.part_pixels * 95 && tint.alpha_changed == 0 && tint.outside * 10 <= tint.changed);
        const SpriteImage no_bodice = *art.CustomPreview(klass, color, Hidden(color, {"bodice"}));
        const PartChange cut = Compare(r, native, no_bodice, bodice);
        CHECK(cut.part_changed * 100 >= cut.part_pixels * 97 && cut.outside * 10 <= cut.changed);
        CHECK(Damage(r, native, no_bodice, [](uint32_t, size_t) { return true; }).created == 0);
        for (const auto& selected : {std::function<bool(uint32_t, size_t)>(is_dress), std::function<bool(uint32_t, size_t)>(is_boots),
                                     std::function<bool(uint32_t, size_t)>(is_hair), std::function<bool(uint32_t, size_t)>(is_hat_piece),
                                     std::function<bool(uint32_t, size_t)>(is_body)}) {
            const PieceDamage d = Damage(r, native, no_bodice, selected);
            CHECK(d.pixels > 0 && d.removed * 100 <= d.pixels && d.moved * 100 <= d.pixels * 3);
        }
        CustomLook reset = Painted(color, {"bodice"});
        reset.ResetPart("bodice");
        CHECK(art.CustomPreview(klass, color, reset)->rgba == native.rgba);
        CHECK(art.CustomPreview(klass, color, EditableLook(std::nullopt, uint8_t(color)))->rgba == native.rgba);

        // Hat and Hat Band hidden: every hat, band and brim pixel and the dark outline pixels of the hat go; head, hair and body stay.
        CustomLook gone{true, uint8_t(color), {}};
        gone.SetPartHidden("hat", true);
        gone.SetPartHidden("hat_band", true);
        const SpriteImage no_hat = *art.CustomPreview(klass, color, gone);
        size_t hat_left = 0, dark_left = 0;
        for (size_t p = 0; p < no_hat.layer.size(); ++p) {
            if (!r.Visible(no_hat, p)) continue;
            const uint32_t id = r.IdAt(no_hat, p);
            hat_left += is_hat_piece(id, p);
            const int sum = no_hat.rgba[p * 4] + no_hat.rgba[p * 4 + 1] + no_hat.rgba[p * 4 + 2];
            dark_left += sum < 90 && !hair->OwnsPiece(id) && id != 1 && !dress->OwnsPiece(id) && !bodice->OwnsPiece(id) && !boots->OwnsPiece(id) &&
                         id != 5012 && !(id >= 1400 && id < 1500) && !(id >= 1000 && id < 1300) && native.rgba[p * 4 + 3] != 0 &&
                         r.PartOf(native, p) == hat;
        }
        CHECK(hat_left == 0 && dark_left == 0);
        for (const auto& selected : {std::function<bool(uint32_t, size_t)>(is_hair), std::function<bool(uint32_t, size_t)>(is_body),
                                     std::function<bool(uint32_t, size_t)>(is_dress), std::function<bool(uint32_t, size_t)>(is_boots),
                                     std::function<bool(uint32_t, size_t)>([&](uint32_t id, size_t) { return bodice->OwnsPiece(id); })}) {
            const PieceDamage d = Damage(r, native, no_hat, selected);
            CHECK(d.pixels > 0 && d.removed * 100 <= d.pixels && d.moved * 100 <= d.pixels * 3);
        }
    }

    // Headgear in the game atlas covers every hat piece of the in-game model, not only the ones the select pose draws.
    const std::vector<RegionMap>& maps = *art.Regions(klass);
    const std::optional<Mbs> game = ParseMbs(cpk.Read(*cpk.Find(GameModelName(klass))));
    CHECK(game.has_value());
    if (game) {
        size_t hat_quads = 0, covered = 0;
        std::set<uint32_t> seen;
        for (const MbsLayer& layer : game->layers) {
            if (layer.texture != 0 || !is_hat_piece(layer.id, 0)) continue;
            const MbsQuad& q = game->sources[layer.source];
            if (q.center.x < 0.0f || q.center.x > 1.0f || q.center.y < 0.0f || q.center.y > 1.0f) continue;
            seen.insert(layer.id);
            ++hat_quads;
            const int qx = int(q.center.x * float(maps.front().width)), qy = int(q.center.y * float(maps.front().height));
            covered += (maps.front().Pieces(qx, qy) & PieceBitOf(klass, *hat)) != 0 || maps.front().At(qx, qy) == 2 || maps.front().At(qx, qy) == 6;
        }
        CHECK(seen.size() >= 20 && hat_quads > 1000 && covered * 100 >= hat_quads * 98);
        size_t hair_quads = 0, hair_covered = 0;
        for (const MbsLayer& layer : game->layers) {
            if (layer.texture != 0 || !hair->OwnsPiece(layer.id)) continue;
            const MbsQuad& q = game->sources[layer.source];
            if (q.center.x < 0.0f || q.center.x > 1.0f || q.center.y < 0.0f || q.center.y > 1.0f) continue;
            ++hair_quads;
            hair_covered += (maps.front().Pieces(int(q.center.x * float(maps.front().width)), int(q.center.y * float(maps.front().height))) & PieceBitOf(klass, *hair)) != 0;
        }
        CHECK(hair_quads > 1000 && hair_covered * 100 >= hair_quads * 90);
    }
}

// Pixels of `part` in the native preview, and how many of them a changed preview moved or removed.
struct PartEffect {
    size_t pixels = 0, moved = 0, removed = 0;
};
PartEffect EffectOn(const PartRender& r, const SpriteImage& native, const SpriteImage& after, const CustomPart* part) {
    PartEffect effect;
    for (size_t p = 0; p < native.layer.size(); ++p) {
        if (!r.Visible(native, p) || r.PartOf(native, p) != part) continue;
        ++effect.pixels;
        effect.moved += PartRender::Delta(native, after, p) > 24;
        effect.removed += int(after.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]);
    }
    return effect;
}

// Pixels a preview still draws from one texture id.
size_t DrawnFrom(const SpriteImage& image, uint8_t texture) {
    size_t drawn = 0;
    for (size_t p = 0; p < image.layer.size(); ++p) drawn += image.layer[p] != kNoLayer && image.texture[p] == texture;
    return drawn;
}

// Native pixels drawn from one texture id, and how many of them a changed preview moved or removed.
PartEffect EffectOnTexture(const SpriteImage& native, const SpriteImage& after, uint8_t texture) {
    PartEffect effect;
    for (size_t p = 0; p < native.layer.size(); ++p) {
        if (native.layer[p] == kNoLayer || native.rgba[p * 4 + 3] < 64 || native.texture[p] != texture) continue;
        ++effect.pixels;
        effect.moved += PartRender::Delta(native, after, p) > 24;
        effect.removed += int(after.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]);
    }
    return effect;
}

void TestSorceressSplit(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kSorceress;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const PartRender r{art, klass, *select};
    const CustomPart* skin = FindCustomPart(klass, "skin");
    const CustomPart* lace = FindCustomPart(klass, "lace");
    const CustomPart* frills = FindCustomPart(klass, "frills");
    const CustomPart* eye = FindCustomPart(klass, "eye");
    const CustomPart* hair = FindCustomPart(klass, "hair");
    const CustomPart* dress = FindCustomPart(klass, "dress");
    const CustomPart* bodice = FindCustomPart(klass, "bodice");
    CHECK(skin && lace && frills && eye && hair && dress && bodice);
    if (!skin || !lace || !frills || !eye || !hair || !dress || !bodice) return;
    CHECK(lace->label == "Bust Lace" && frills->label == "Sleeve Frills" && eye->label == "Eyes");
    CHECK(lace->mark == PaintedMark::kDyed && frills->mark == PaintedMark::kDyed);

    const RegionMap& map = art.Regions(klass)->front();
    size_t lace_texels = 0, frill_texels = 0, eye_texels = 0;
    for (const uint16_t v : map.pieces) {
        lace_texels += (v & PieceBitOf(klass, *lace)) != 0;
        frill_texels += (v & PieceBitOf(klass, *frills)) != 0;
        eye_texels += (v & PieceBitOf(klass, *eye)) != 0;
    }
    CHECK(lace_texels > 2000 && frill_texels > 300 && eye_texels > 300);
    std::vector<FtxSurface> presets;
    for (int c = 0; c < kNativeColorCount; ++c) presets.push_back(*ReadFtxSurface(cpk.Read(*cpk.Find(AtlasName(klass, c))), 0));
    const auto dyed = [&](const SpriteImage& image, size_t p) {
        std::array<std::array<uint8_t, 4>, kNativeColorCount> t{};
        const int x = int(image.texel[p] % uint32_t(map.width)), y = int(image.texel[p] / uint32_t(map.width));
        for (int c = 0; c < kNativeColorCount; ++c) t[size_t(c)] = presets[size_t(c)].Texel(x, y);
        return Dyed(t, kDyedCoreShift, kDyedCoreSaturation);
    };
    // The skin's own tone through the presets, from the texels it owns.
    std::vector<std::pair<float, float>> skin_tone(kNativeColorCount);
    size_t skin_samples = 0;
    for (int y = 0; y < map.height; y += 2) {
        for (int x = 0; x < map.width; x += 2) {
            if (!(map.Pieces(x, y) & PieceBitOf(klass, *skin)) || presets[0].Texel(x, y)[3] < 255) continue;
            for (int c = 0; c < kNativeColorCount; ++c) {
                const auto [red, blue] = TexelChroma(presets[size_t(c)].Texel(x, y));
                skin_tone[size_t(c)].first += red;
                skin_tone[size_t(c)].second += blue;
            }
            ++skin_samples;
        }
    }
    for (auto& [red, blue] : skin_tone) {
        red /= float(std::max<size_t>(skin_samples, 1));
        blue /= float(std::max<size_t>(skin_samples, 1));
    }
    CHECK(skin_samples > 1000);
    // Another part's colour reaches only the blended rim of a part (the frills are small and mostly rim).
    const auto unmoved = [](const PartEffect& e) { return e.pixels > 0 && e.moved * 100 <= e.pixels * 5; };

    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        // The three marked areas are garments of their own: the lace on both sides of the bust and the arm frill.
        size_t lace_left = 0, lace_right = 0, frill_arm = 0, skin_dyed = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (!r.Visible(native, p) || native.texture[p] != 0) continue;
            const uint32_t id = r.IdAt(native, p);
            const CustomPart* part = r.PartOf(native, p);
            lace_left += part == lace && (id == 1010 || id == 1012);
            lace_right += part == lace && id == 1011;
            frill_arm += part == frills && id == 1202;
            skin_dyed += part == skin && (id == 1010 || id == 1011 || id == 1012 || id == 1202) && dyed(native, p);
        }
        CHECK(lace_left > 300 && lace_right > 150 && frill_arm > 100);
        CHECK(skin_dyed == 0);

        // Each colour is independent.
        const SpriteImage lace_red = *art.CustomPreview(klass, color, Painted(color, {"lace"}, {220, 30, 30}));
        const PartEffect lace_changed = EffectOn(r, native, lace_red, lace);
        CHECK(lace_changed.moved * 100 >= lace_changed.pixels * 90 && lace_changed.removed == 0);
        CHECK(unmoved(EffectOn(r, native, lace_red, frills)) && unmoved(EffectOn(r, native, lace_red, skin)));
        const SpriteImage frill_blue = *art.CustomPreview(klass, color, Painted(color, {"frills"}, {30, 90, 230}));
        const PartEffect frill_changed = EffectOn(r, native, frill_blue, frills);
        CHECK(frill_changed.moved * 100 >= frill_changed.pixels * 85);
        CHECK(unmoved(EffectOn(r, native, frill_blue, lace)) && unmoved(EffectOn(r, native, frill_blue, skin)));
        const SpriteImage skin_tan = *art.CustomPreview(klass, color, Painted(color, {"skin"}, {40, 150, 60}));
        const PartEffect skin_changed = EffectOn(r, native, skin_tan, skin);
        CHECK(skin_changed.moved * 100 >= skin_changed.pixels * 80);
        CHECK(unmoved(EffectOn(r, native, skin_tan, lace)));
        CHECK(unmoved(EffectOn(r, native, skin_tan, frills)));
        CHECK(unmoved(EffectOn(r, native, skin_tan, eye)));

        // Skin hidden: the garments stay, and so do the eyes while they are shown.
        const SpriteImage bare = *art.CustomPreview(klass, color, Hidden(color, {"skin"}));
        for (const CustomPart* garment : {lace, frills, bodice, dress}) {
            const PartEffect e = EffectOn(r, native, bare, garment);
            CHECK(e.pixels > 0 && e.removed * 100 <= e.pixels * 3);
        }
        const PartEffect eyes_kept = EffectOn(r, native, bare, eye);
        CHECK(eyes_kept.pixels > 20 && eyes_kept.removed * 100 <= eyes_kept.pixels * 30); // their rim blends with the face
        const PartEffect skin_gone = EffectOn(r, native, bare, skin);
        CHECK(skin_gone.moved * 100 >= skin_gone.pixels * 95);
        // No speck of skin is left on the lace and frill pieces: what still draws there is the dyed cloth.
        size_t garment_left = 0, skin_toned = 0;
        for (size_t p = 0; p < bare.layer.size(); ++p) {
            if (!r.Visible(bare, p) || bare.texture[p] != 0) continue;
            const uint32_t id = r.IdAt(bare, p);
            if (!lace->OwnsPiece(id) && !frills->OwnsPiece(id)) continue;
            std::array<std::array<uint8_t, 4>, kNativeColorCount> t{};
            const int x = int(bare.texel[p] % uint32_t(map.width)), y = int(bare.texel[p] / uint32_t(map.width));
            for (int c = 0; c < kNativeColorCount; ++c) t[size_t(c)] = presets[size_t(c)].Texel(x, y);
            ++garment_left;
            skin_toned += ToneDistance(t, skin_tone) <= kSkinToneCore;
        }
        CHECK(garment_left > 500 && skin_toned == 0);

        // Lace and frills hidden: each goes alone, and nothing is painted in its place.
        for (const CustomPart* garment : {lace, frills}) {
            const SpriteImage gone = *art.CustomPreview(klass, color, Hidden(color, {std::string(garment->key).c_str()}));
            const PartEffect own = EffectOn(r, native, gone, garment);
            size_t left = 0;
            for (size_t p = 0; p < gone.layer.size(); ++p) left += r.Visible(gone, p) && r.PartOf(gone, p) == garment;
            // What lies behind can match the cloth's shade, and the rim blends with its neighbours.
            CHECK(own.pixels > 100 && own.moved * 100 >= own.pixels * 75 && left * 100 <= own.pixels);
            for (const CustomPart* other : {skin, eye, hair, dress, bodice, lace, frills}) {
                if (other == garment) continue;
                const PartEffect e = EffectOn(r, native, gone, other);
                CHECK(e.pixels > 0 && e.removed * 100 <= e.pixels * 3);
            }
            CHECK(Damage(r, native, gone, [](uint32_t, size_t) { return true; }).created == 0);
        }

        // Hair and Dress hidden leave no fragment anywhere.
        const SpriteImage bald = *art.CustomPreview(klass, color, Hidden(color, {"hair"}));
        const PartEffect hair_gone = EffectOn(r, native, bald, hair);
        CHECK(Islands(bald) <= Islands(native));
        CHECK(hair_gone.moved * 100 >= hair_gone.pixels * 97);
        const SpriteImage no_dress = *art.CustomPreview(klass, color, Hidden(color, {"dress"}));
        const PartEffect dress_gone = EffectOn(r, native, no_dress, dress);
        CHECK(Islands(no_dress) <= Islands(native));
        CHECK(dress_gone.moved * 100 >= dress_gone.pixels * 97);
        CHECK(Damage(r, native, no_dress, [](uint32_t, size_t) { return true; }).created == 0);
    }

    // In game: every quad the model draws for the hair or the dress, in any pose, is cleared by hiding the part.
    const std::optional<Mbs> game = ParseMbs(cpk.Read(*cpk.Find(GameModelName(klass))));
    CHECK(game.has_value());
    if (!game) return;
    for (const CustomPart* part : {hair, dress}) {
        const LookShader shader(klass, Hidden(0, {std::string(part->key).c_str()}), map,
                                [&](int x, int y) { return presets[0].Texel(x, y); });
        size_t quads = 0, left = 0;
        for (const MbsLayer& layer : game->layers) {
            if (layer.texture != 0 || !part->OwnsPiece(layer.id)) continue;
            const MbsQuad& q = game->sources[layer.source];
            if (q.center.x < 0.0f || q.center.x > 1.0f || q.center.y < 0.0f || q.center.y > 1.0f) continue;
            const int x = int(q.center.x * float(map.width)), y = int(q.center.y * float(map.height));
            std::array<uint8_t, 4> texel = presets[0].Texel(x, y);
            if (texel[3] < 64) continue;
            ++quads;
            shader.ApplyAt(x, y, texel);
            left += texel[3] != 0;
        }
        CHECK(quads > 1000 && left == 0);
    }
}

// The part whose look a texel of an atlas surface follows: its piece part, else its region's part.
const CustomPart* OwnerOfTexel(CharacterClass klass, const RegionMap& map, int x, int y) {
    const uint16_t owned = map.Pieces(x, y);
    if (owned) {
        for (const CustomPart& part : CustomPartsOf(klass)) {
            if (const uint16_t bit = PieceBitOf(klass, part); bit && (owned & bit)) return &part;
        }
        return nullptr;
    }
    return PartOfRegion(klass, map.At(x, y));
}

struct BodyAtlas {
    std::vector<uint8_t> pack;
    std::vector<FtxSurface> surfaces; // by BodySurfacesOf
};
BodyAtlas ReadBodyAtlas(CpkArchive& cpk, CharacterClass klass, int color) {
    BodyAtlas atlas{cpk.Read(*cpk.Find(AtlasName(klass, color))), {}};
    for (const BodySurface& body : BodySurfacesOf(klass)) atlas.surfaces.push_back(*ReadFtxSurface(atlas.pack, body.surface));
    return atlas;
}

// What the pose checks read again and again: a class's game model and its palette-0 atlas, whose BC7 blocks decode once
// per surface. One other palette is kept; the reference to it lasts until a different palette is asked for.
struct PoseSources {
    std::optional<Mbs> game;
    BodyAtlas atlas;
    int other_color = -1;
    BodyAtlas other;
};
std::map<std::pair<const CpkArchive*, CharacterClass>, PoseSources>& PoseSourceCache() {
    static std::map<std::pair<const CpkArchive*, CharacterClass>, PoseSources> cache;
    return cache;
}
struct PoseSourceScope {
    ~PoseSourceScope() { PoseSourceCache().clear(); }
};
PoseSources& PoseSourcesOf(CpkArchive& cpk, CharacterClass klass) {
    auto& cache = PoseSourceCache();
    const auto key = std::make_pair(static_cast<const CpkArchive*>(&cpk), klass);
    if (const auto found = cache.find(key); found != cache.end()) return found->second;
    PoseSources sources{ParseMbs(cpk.Read(*cpk.Find(GameModelName(klass)))), ReadBodyAtlas(cpk, klass, 0), -1, {}};
    return cache.emplace(key, std::move(sources)).first->second;
}
const BodyAtlas& PoseAtlas(CpkArchive& cpk, CharacterClass klass, int color) {
    PoseSources& sources = PoseSourcesOf(cpk, klass);
    if (color == 0) return sources.atlas;
    if (sources.other_color != color) {
        sources.other = ReadBodyAtlas(cpk, klass, color);
        sources.other_color = color;
    }
    return sources.other;
}

// Texels of every body surface (a sample of them) that a look changes, split by whether their owner is one of `parts`.
struct AtlasChange {
    size_t inside = 0, inside_changed = 0, outside_changed = 0, inside_cleared = 0;
    size_t inside_baked = 0; // painted over the body: hidden, they show their underlay
};
AtlasChange ChangeOnAtlas(CharacterClass klass, const std::vector<RegionMap>& maps, const BodyAtlas& atlas, const CustomLook& look,
                          std::initializer_list<const CustomPart*> parts) {
    AtlasChange change;
    for (size_t b = 0; b < maps.size() && b < atlas.surfaces.size(); ++b) {
        const RegionMap& map = maps[b];
        const FtxSurface& surface = atlas.surfaces[b];
        const LookShader shader(klass, look, map, [&](int x, int y) { return surface.Texel(x, y); });
        for (int y = 1; y < map.height; y += 3) {
            for (int x = 1; x < map.width; x += 3) {
                const std::array<uint8_t, 4> before = surface.Texel(x, y);
                if (!before[3] || !map.At(x, y)) continue;
                std::array<uint8_t, 4> after = before;
                shader.ApplyAt(x, y, after);
                const CustomPart* owner = OwnerOfTexel(klass, map, x, y);
                const bool mine = std::find(parts.begin(), parts.end(), owner) != parts.end();
                change.inside += mine;
                change.inside_changed += mine && after != before;
                change.inside_cleared += mine && after[3] == 0;
                change.inside_baked += mine && !owner->baked_underlay.empty() && (map.Pieces(x, y) & kBakedPiece);
                change.outside_changed += !mine && after != before;
            }
        }
    }
    return change;
}

uint64_t ImageHash(const SpriteImage& image) {
    uint64_t hash = 1469598103934665603ull;
    for (const uint8_t byte : image.rgba) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}

// The in-game atlas of a look matches the shader texel for texel (within BC7), keeps every untouched block byte for
// byte, and draws the select pose as the Editor preview draws it.
void CheckServedLook(CharacterArt& art, CpkArchive& cpk, CharacterClass klass, const Mbs& select, const CustomLook& look) {
    const std::vector<RegionMap>& maps = *art.Regions(klass);
    const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, look.base);
    const std::optional<std::vector<uint8_t>> served = CustomizeAtlas(atlas.pack, maps, klass, look);
    CHECK(served && *served != atlas.pack && served->size() == atlas.pack.size());
    if (!served) return;
    const std::span<const BodySurface> bodies = BodySurfacesOf(klass);
    std::vector<FtxSurface> served_surfaces;
    for (size_t b = 0; b < bodies.size() && b < maps.size(); ++b) {
        const FtxSurface& before = atlas.surfaces[b];
        const std::optional<FtxSurface> after = ReadFtxSurface(*served, bodies[b].surface);
        const std::optional<FtxSurfaceLayout> layout = FtxLayoutOf(atlas.pack, bodies[b].surface);
        CHECK(after && layout);
        if (!after || !layout) return;
        const LookShader shader(klass, look, maps[b], [&](int x, int y) { return before.Texel(x, y); });
        double error = 0.0;
        size_t samples = 0, untouched_differ = 0, transparent_shown = 0;
        for (int by = 0; by < layout->height / 4; by += 2) {
            for (int bx = 0; bx < layout->width / 4; bx += 2) {
                bool touched = false;
                for (int t = 0; t < 16 && !touched; ++t) touched = shader.ChangesAt(bx * 4 + (t & 3), by * 4 + (t >> 2));
                const size_t at = FtxBlockOffset(*layout, bx, by);
                if (!touched) {
                    untouched_differ += std::memcmp(atlas.pack.data() + at, served->data() + at, 16) != 0;
                    continue;
                }
                for (int t = 0; t < 16; ++t) {
                    const int x = bx * 4 + (t & 3), y = by * 4 + (t >> 2);
                    std::array<uint8_t, 4> expected = before.Texel(x, y);
                    shader.ApplyAt(x, y, expected);
                    const std::array<uint8_t, 4> got = after->Texel(x, y);
                    if (!expected[3]) { // a cleared texel stays cleared; its colour only pads the edge beside it
                        transparent_shown += got[3] != 0;
                        continue;
                    }
                    for (int c = 0; c < 4; ++c) error += std::abs(int(got[c]) - int(expected[c]));
                    samples += 4;
                }
            }
        }
        CHECK(untouched_differ == 0 && transparent_shown == 0 && (samples == 0 || error / double(samples) < 4.0));
        served_surfaces.push_back(*after);
    }
    std::vector<FtxSurface> weapons;
    for (size_t w = 0; w < WeaponTexturesOf(klass).size(); ++w) {
        const std::vector<uint8_t> pack = cpk.Read(*cpk.Find(WeaponAtlasName(klass, WeaponTexturesOf(klass)[w])));
        const std::optional<std::vector<uint8_t>> weapon = CustomizeWeapon(pack, klass, w, look);
        CHECK(weapon.has_value());
        if (!weapon) return;
        weapons.push_back(*ReadFtxSurface(*weapon, 0));
    }
    SpriteRequest request;
    request.mbs = &select;
    request.animation = PreviewAnimation(klass);
    request.scale = 2.0f;
    for (size_t b = 0; b < served_surfaces.size(); ++b) request.textures[bodies[b].texture] = &served_surfaces[b];
    for (size_t w = 0; w < weapons.size(); ++w) request.textures[WeaponTexturesOf(klass)[w].texture] = &weapons[w];
    const SpriteImage runtime = RenderSprite(request);
    const SpriteImage preview = *art.CustomPreview(klass, look.base, look);
    CHECK(runtime.width == preview.width && runtime.height == preview.height && runtime.rgba.size() == preview.rgba.size());
    if (runtime.rgba.size() != preview.rgba.size()) return;
    // Compared as seen: colour weighted by alpha, and alpha. A transparent texel's colour shows nowhere.
    double difference = 0.0;
    for (size_t p = 0; p < runtime.layer.size(); ++p) {
        const uint8_t* a = &runtime.rgba[p * 4];
        const uint8_t* b = &preview.rgba[p * 4];
        for (int c = 0; c < 3; ++c) difference += std::abs(int(a[c]) * a[3] - int(b[c]) * b[3]) / 255.0;
        difference += std::abs(int(a[3]) - int(b[3]));
    }
    CHECK(difference / double(runtime.rgba.size()) < 1.0);
}

// A frame of a gameplay animation of the in-game model, drawn from the atlas with the look applied as the game's is. A
// track, when given, is drawn alone: tracks run on their own clocks, so the same frame index of two is not one moment.
SpriteImage RenderGamePose(CpkArchive& cpk, const std::vector<RegionMap>& maps, CharacterClass klass, const Mbs& game,
                           std::string_view animation, size_t frame, const CustomLook& look, std::optional<size_t> track = std::nullopt) {
    const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, look.base);
    const std::span<const BodySurface> bodies = BodySurfacesOf(klass);
    const std::span<const WeaponTexture> weapon_textures = WeaponTexturesOf(klass);
    std::vector<FtxSurface> weapons;
    for (const WeaponTexture& weapon : weapon_textures) weapons.push_back(*ReadFtxSurface(cpk.Read(*cpk.Find(WeaponAtlasName(klass, weapon))), 0));
    SpriteRequest request;
    request.mbs = &game;
    for (size_t a = 0; a < game.animations.size(); ++a) {
        if (game.animations[a].name == animation) request.animation = a;
    }
    request.frame = frame;
    std::set<uint32_t> drawn;
    if (track) {
        const MbsAnimation& anim = game.animations[request.animation];
        const MbsTrack& run = game.tracks[anim.first_track + *track];
        const MbsKey& key = game.keys[game.frames[run.first_frame + std::min<size_t>(frame, run.frame_count - 1)].key];
        for (uint32_t i = 0; i < key.layer_count; ++i) drawn.insert(key.first_layer + i);
        request.visible = [&drawn](uint32_t layer) { return drawn.count(layer) > 0; };
    }
    for (size_t b = 0; b < bodies.size(); ++b) request.textures[bodies[b].texture] = &atlas.surfaces[b];
    for (size_t w = 0; w < weapons.size(); ++w) request.textures[weapon_textures[w].texture] = &weapons[w];
    std::vector<LookShader> shaders;
    std::vector<WeaponShader> weapon_shaders;
    if (look.active()) {
        for (size_t b = 0; b < bodies.size() && b < maps.size(); ++b) {
            const FtxSurface* surface = &atlas.surfaces[b];
            shaders.emplace_back(klass, look, maps[b], [surface](int x, int y) { return surface->Texel(x, y); });
        }
        for (size_t w = 0; w < weapons.size(); ++w) {
            const FtxSurface* surface = &weapons[w];
            weapon_shaders.emplace_back(klass, look, w, [surface](int x, int y) { return surface->Texel(x, y); }, surface->width(),
                                        surface->height());
        }
        request.shade = [&](uint32_t, uint8_t texture, int x, int y, std::array<uint8_t, 4>& texel) {
            for (size_t b = 0; b < shaders.size(); ++b) {
                if (bodies[b].texture == texture) shaders[b].ApplyAt(x, y, texel);
            }
            for (size_t w = 0; w < weapon_shaders.size(); ++w) {
                if (weapon_textures[w].texture == texture) weapon_shaders[w].Apply(texel);
            }
        };
    }
    return RenderSprite(request);
}

// What a look does to the texels the in-game model draws for the `selected` pieces in every pose, on each body surface
// of preset 0's atlas; texels that other pieces' quads also cover (`excluded`) are left out.
struct PoseTexels {
    size_t texels = 0, cleared = 0, changed = 0, region1 = 0, region1_cleared = 0;
    size_t cleared_apart = 0; // cleared outside region 1 and not next to it
};
PoseTexels LookInPoses(CharacterArt& art, CpkArchive& cpk, CharacterClass klass, const std::function<bool(uint32_t)>& selected,
                       const std::function<bool(uint32_t)>& excluded, const CustomLook& look) {
    PoseTexels result;
    const std::vector<RegionMap>* maps = art.Regions(klass);
    const std::optional<Mbs>& game = PoseSourcesOf(cpk, klass).game;
    CHECK(maps != nullptr && game.has_value());
    if (!maps || !game) return result;
    const std::span<const BodySurface> bodies = BodySurfacesOf(klass);
    const BodyAtlas& atlas = PoseAtlas(cpk, klass, 0);
    for (size_t b = 0; b < bodies.size() && b < maps->size() && b < atlas.surfaces.size(); ++b) {
        const RegionMap& map = (*maps)[b];
        std::vector<uint8_t> mask(size_t(map.width) * size_t(map.height), 0); // 1 selected, 2 excluded
        for (const MbsLayer& layer : game->layers) {
            const bool take = selected(layer.id), drop = excluded(layer.id);
            if (layer.texture != bodies[b].texture || (!take && !drop)) continue;
            float x0 = 1.0f, y0 = 1.0f, x1 = 0.0f, y1 = 0.0f;
            for (const MbsPoint& c : game->sources[layer.source].corners) {
                x0 = std::min(x0, c.x), y0 = std::min(y0, c.y), x1 = std::max(x1, c.x), y1 = std::max(y1, c.y);
            }
            if (x0 < 0.0f || y0 < 0.0f || x1 > 1.0f || y1 > 1.0f) continue;
            const int right = std::min(map.width, int(std::ceil(x1 * float(map.width))));
            const int bottom = std::min(map.height, int(std::ceil(y1 * float(map.height))));
            for (int y = int(y0 * float(map.height)); y < bottom; ++y) {
                for (int x = int(x0 * float(map.width)); x < right; ++x) {
                    uint8_t& m = mask[size_t(y) * size_t(map.width) + size_t(x)];
                    m = drop ? uint8_t(2) : std::max<uint8_t>(m, 1);
                }
            }
        }
        const LookShader shader(klass, look, map, [&](int x, int y) { return atlas.surfaces[b].Texel(x, y); });
        for (int y = 0; y < map.height; ++y) {
            for (int x = 0; x < map.width; ++x) {
                if (mask[size_t(y) * size_t(map.width) + size_t(x)] != 1) continue;
                const std::array<uint8_t, 4> native = atlas.surfaces[b].Texel(x, y);
                if (native[3] < 64) continue;
                std::array<uint8_t, 4> texel = native;
                shader.ApplyAt(x, y, texel);
                const bool region1 = map.At(x, y) == 1;
                bool near_region1 = region1;
                for (int dy = -1; dy <= 1 && !near_region1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (x + dx >= 0 && y + dy >= 0 && x + dx < map.width && y + dy < map.height && map.At(x + dx, y + dy) == 1) near_region1 = true;
                    }
                }
                ++result.texels;
                result.cleared_apart += texel[3] == 0 && !near_region1;
                result.cleared += texel[3] == 0;
                result.changed += texel != native;
                result.region1 += region1;
                result.region1_cleared += region1 && texel[3] == 0;
            }
        }
    }
    return result;
}

// A texel deep inside one part of a piece, read from the atlases by hand: the part that has to own it.
struct PoseAnchor {
    uint8_t surface;
    uint32_t piece;
    int x, y;
    const char* part;
};

// Whether a texel is a colour lightened or darkened alike in every channel, as Recolor shades it.
bool ShadeOf(const std::array<uint8_t, 4>& texel, Rgb color) {
    for (int shift = -255; shift <= 255; ++shift) {
        if (std::clamp(color.r + shift, 0, 255) == texel[0] && std::clamp(color.g + shift, 0, 255) == texel[1] &&
            std::clamp(color.b + shift, 0, 255) == texel[2]) {
            return true;
        }
    }
    return false;
}

// Every anchor is its part's and follows only that part: in the looks given, and as each part alone is painted.
void CheckPoseAnchors(CharacterArt& art, CpkArchive& cpk, CharacterClass klass, std::span<const PoseAnchor> anchors,
                      const std::vector<CustomLook>& looks) {
    const std::vector<RegionMap>* maps = art.Regions(klass);
    const std::optional<Mbs>& game = PoseSourcesOf(cpk, klass).game;
    CHECK(maps != nullptr && game.has_value());
    if (!maps || !game) return;
    const std::span<const BodySurface> bodies = BodySurfacesOf(klass);
    const auto drawn = [&](const PoseAnchor& a) {
        const float u = (float(a.x) + 0.5f) / float((*maps)[a.surface].width), v = (float(a.y) + 0.5f) / float((*maps)[a.surface].height);
        return std::any_of(game->layers.begin(), game->layers.end(), [&](const MbsLayer& layer) {
            if (layer.id != a.piece || layer.texture != bodies[a.surface].texture) return false;
            const auto& c = game->sources[layer.source].corners;
            const auto [x0, x1] = std::minmax({c[0].x, c[1].x, c[2].x, c[3].x});
            const auto [y0, y1] = std::minmax({c[0].y, c[1].y, c[2].y, c[3].y});
            return u >= x0 && u <= x1 && v >= y0 && v <= y1;
        });
    };
    std::vector<const PoseAnchor*> owned;
    for (const PoseAnchor& a : anchors) {
        const CustomPart* owner = OwnerOfTexel(klass, (*maps)[a.surface], a.x, a.y);
        const bool right = drawn(a) && owner == FindCustomPart(klass, a.part);
        if (!right)
            std::printf("%s piece %u at %d,%d: %s expected, %s found\n", std::string(ClassName(klass)).c_str(), unsigned(a.piece), a.x, a.y, a.part,
                        owner ? std::string(owner->key).c_str() : "no part");
        CHECK(right);
        if (right) owned.push_back(&a);
    }
    const auto check = [&](const BodyAtlas& atlas, const CustomLook& look) {
        for (size_t b = 0; b < maps->size() && b < atlas.surfaces.size(); ++b) {
            const RegionMap& map = (*maps)[b];
            const FtxSurface& surface = atlas.surfaces[b];
            const LookShader shader(klass, look, map, [&](int x, int y) { return surface.Texel(x, y); });
            size_t wrong = 0;
            for (const PoseAnchor* a : owned) {
                if (a->surface != b) continue;
                const std::array<uint8_t, 4> native = surface.Texel(a->x, a->y);
                std::array<uint8_t, 4> after = native;
                shader.ApplyAt(a->x, a->y, after);
                const CustomPart* part = FindCustomPart(klass, a->part);
                const PartLook* chosen = look.Find(a->part);
                bool right = after == native;
                if (chosen && chosen->hidden) {
                    const bool baked = !part->baked_underlay.empty() && (map.Pieces(a->x, a->y) & kBakedPiece);
                    const PartLook* under = baked ? look.Find(part->baked_underlay) : nullptr;
                    right = baked ? after[3] == native[3] && after != native : after[3] == 0;
                    if (under && under->color) right = right && ShadeOf(after, *under->color);
                } else if (chosen && chosen->color) {
                    right = after[3] == native[3] && ShadeOf(after, *chosen->color);
                }
                if (!right) std::printf("%s piece %u at %d,%d: the %s is wrong\n", std::string(ClassName(klass)).c_str(), unsigned(a->piece), a->x, a->y, a->part);
                wrong += !right;
            }
            CHECK(wrong == 0);
        }
    };
    for (const CustomLook& look : looks) check(PoseAtlas(cpk, klass, look.base), look);
    for (const CustomPart& part : CustomPartsOf(klass)) {
        if (part.weapon < 0) check(PoseAtlas(cpk, klass, 0), Painted(0, {std::string(part.key).c_str()}, {255, 0, 128}));
    }
    // In every native palette, each part in a colour of its own.
    static constexpr Rgb kHues[] = {{200, 40, 40}, {40, 160, 60}, {50, 80, 210}, {210, 180, 40}, {160, 50, 190}, {40, 180, 190}, {220, 120, 40},
                                    {120, 90, 60}, {230, 110, 170}, {100, 110, 130}, {150, 200, 80}, {90, 40, 110}, {30, 110, 110}, {190, 150, 120}};
    for (int color = 0; color < kNativeColorCount; ++color) {
        CustomLook dressed{true, uint8_t(color), {}};
        size_t hue = 0;
        for (const CustomPart& part : CustomPartsOf(klass)) {
            if (part.weapon < 0) dressed.SetPartColor(part.key, kHues[hue++ % std::size(kHues)]);
        }
        check(PoseAtlas(cpk, klass, color), dressed);
    }
}

// The texels only effect pieces draw are the same whatever every part wears.
void CheckEffectPieces(CharacterArt& art, CpkArchive& cpk, CharacterClass klass, const std::function<bool(uint32_t)>& effect, size_t least) {
    CustomLook painted{true, 0, {}}, hidden{true, 0, {}};
    for (const CustomPart& part : CustomPartsOf(klass)) {
        if (part.weapon >= 0) continue;
        painted.SetPartColor(part.key, {255, 0, 128});
        hidden.SetPartHidden(part.key, true);
    }
    for (const CustomLook& look : {painted, hidden}) {
        const PoseTexels texels = LookInPoses(art, cpk, klass, effect, [&](uint32_t id) { return !effect(id); }, look);
        CHECK(texels.texels > least && texels.changed == 0);
    }
}

// Issue #107, without game files: pieces that paint several parts side by side, all clustered into one colour region as
// the real atlases are, are told apart by material; hidden, a part painted over the body shows it.
struct PaintedAtlas {
    static constexpr int kSide = 256;
    using Tones = std::array<Rgb, kNativeColorCount>;
    std::vector<Tones> tones{Tones{}};
    std::vector<uint8_t> tone = std::vector<uint8_t>(size_t(kSide) * kSide, 0); // 0: transparent
    RegionMap map{kSide, kSide, std::vector<uint8_t>(size_t(kSide) * kSide, 0), {}};
    Mbs model;
    void Piece(uint32_t id, int x0, int y0, int x1, int y1, uint8_t texture) {
        const auto at = [](int x, int y) { return MbsPoint{float(x) / kSide, float(y) / kSide}; };
        MbsQuad quad;
        quad.center = {float(x0 + x1) / 2 / kSide, float(y0 + y1) / 2 / kSide};
        quad.corners = {at(x0, y0), at(x1, y0), at(x1, y1), at(x0, y1)};
        MbsLayer layer;
        layer.id = id;
        layer.texture = texture;
        layer.source = uint16_t(model.sources.size());
        model.sources.push_back(quad);
        model.layers.push_back(layer);
    }
    void Paint(int x0, int y0, int x1, int y1, uint8_t region, const Tones& colors) {
        tones.push_back(colors);
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                tone[size_t(y) * kSide + size_t(x)] = uint8_t(tones.size() - 1);
                map.region[size_t(y) * kSide + size_t(x)] = region;
            }
        }
    }
    std::array<uint8_t, 4> Texel(int preset, int x, int y) const {
        const uint8_t index = tone[size_t(y) * kSide + size_t(x)];
        const Rgb color = tones[index][size_t(preset)];
        return {color.r, color.g, color.b, uint8_t(index ? 255 : 0)};
    }
    void Build(CharacterClass klass) {
        SurfaceTexels texels{{}, kSide, kSide, BodySurfacesOf(klass).front().texture};
        for (int p = 0; p < kNativeColorCount; ++p) texels.presets.push_back([this, p](int x, int y) { return Texel(p, x, y); });
        std::vector<RegionMap> maps{map};
        BuildPiecePlanes(klass, model, maps, std::span<const SurfaceTexels>(&texels, 1));
        map = maps.front();
    }
    std::array<uint8_t, 4> Seen(CharacterClass klass, const CustomLook& look, int x, int y) const {
        std::array<uint8_t, 4> texel = Texel(look.base, x, y);
        LookShader(klass, look, map, [this, &look](int tx, int ty) { return Texel(look.base, tx, ty); }).ApplyAt(x, y, texel);
        return texel;
    }
};

void TestSharedPieces() {
    using enum CharacterClass;
    const auto bit = [](CharacterClass klass, const char* key) { return PieceBitOf(klass, *FindCustomPart(klass, key)); };
    const Rgb purple{0x96, 0x06, 0xB0}, blue{0x20, 0x60, 0xD0};
    {
        // The Dwarf rolled up (260), a cuffed arm (405) and a flash (276), all in the skin's region.
        PaintedAtlas a;
        const uint8_t body = BodySurfacesOf(kDwarf).front().texture;
        a.Piece(260, 16, 16, 112, 112, body);
        a.Paint(40, 16, 72, 40, 5, {{{177, 184, 170}, {130, 114, 82}, {198, 150, 79}, {146, 139, 167}, {121, 152, 159}}}); // feather
        a.Paint(16, 40, 64, 112, 5, {{{150, 106, 48}, {138, 74, 24}, {42, 27, 12}, {175, 136, 80}, {179, 131, 74}}});      // skin
        a.Paint(64, 40, 112, 112, 5, {{{53, 48, 42}, {86, 25, 19}, {53, 48, 42}, {34, 30, 26}, {66, 75, 41}}});            // cape
        a.Piece(405, 128, 16, 176, 64, body);
        a.Paint(128, 16, 152, 64, 5, {{{150, 106, 48}, {138, 74, 24}, {42, 27, 12}, {175, 136, 80}, {179, 131, 74}}});
        a.Paint(152, 16, 176, 64, 5, {{{149, 135, 119}, {40, 33, 27}, {127, 101, 1}, {54, 60, 48}, {147, 130, 2}}});
        a.Piece(276, 128, 128, 144, 144, body);
        a.Paint(128, 128, 144, 144, 5, {{{250, 250, 250}, {250, 250, 250}, {250, 250, 250}, {250, 250, 250}, {250, 250, 250}}});
        a.Build(kDwarf);
        CHECK(a.map.Pieces(56, 28) == bit(kDwarf, "feather")); // past the body's outline
        CHECK(a.map.Pieces(40, 80) == 0 && OwnerOfTexel(kDwarf, a.map, 40, 80) == FindCustomPart(kDwarf, "skin"));
        CHECK(a.map.Pieces(88, 80) == (bit(kDwarf, "cape") | kBakedPiece));
        CHECK(OwnerOfTexel(kDwarf, a.map, 140, 40) == FindCustomPart(kDwarf, "skin") && a.map.Pieces(164, 40) == bit(kDwarf, "wrist_guards"));
        CHECK(a.map.Pieces(136, 136) == kEffectPiece && OwnerOfTexel(kDwarf, a.map, 136, 136) == nullptr);

        // Worn and taken off in turn on one map, as the Editor and the game do: each look starts from the native colours.
        CustomLook look = Hidden(1, {"cape", "feather"});
        look.SetPartColor("skin", purple);
        for (int round = 0; round < 2; ++round) {
            const std::array<uint8_t, 4> under = a.Seen(kDwarf, look, 88, 80);
            CHECK(under[3] == 255 && ShadeOf(under, purple) && a.Seen(kDwarf, look, 56, 28)[3] == 0);
            CHECK(ShadeOf(a.Seen(kDwarf, look, 40, 80), purple) && ShadeOf(a.Seen(kDwarf, look, 140, 40), purple));
            CHECK(a.Seen(kDwarf, look, 164, 40) == a.Texel(1, 164, 40) && a.Seen(kDwarf, look, 136, 136) == a.Texel(1, 136, 136));
            look.SetPartHidden("cape", false);
            look.SetPartColor("cape", blue);
            CHECK(ShadeOf(a.Seen(kDwarf, look, 88, 80), blue) && ShadeOf(a.Seen(kDwarf, look, 40, 80), purple));
            look.ResetPart("cape");
            CHECK(a.Seen(kDwarf, look, 88, 80) == a.Texel(1, 88, 80));
            look.SetPartHidden("cape", true);
        }
        look.ResetOverrides();
        for (const auto& [x, y] : std::vector<std::pair<int, int>>{{56, 28}, {40, 80}, {88, 80}, {164, 40}, {136, 136}}) CHECK(a.Seen(kDwarf, look, x, y) == a.Texel(1, x, y));
        for (const CustomPart& part : CustomPartsOf(kDwarf)) CHECK(a.Seen(kDwarf, Hidden(0, {std::string(part.key).c_str()}), 136, 136) == a.Texel(0, 136, 136));
        // The marks outlive the cache; a part alone never carries an effect's.
        const std::vector<uint8_t> stored = SerializePiecePlane(a.map.width, a.map.height, a.map.pieces, "id");
        CHECK(ParsePiecePlane(stored, "id", a.map.width, a.map.height) == a.map.pieces);
    }
    for (const CharacterClass klass : kCharacterClasses) {
        for (const CustomPart& part : CustomPartsOf(klass)) CHECK((PieceBitOf(klass, part) & (kEffectPiece | kBakedPiece)) == 0);
    }
    {
        // The Amazon's hips (541), a tattooed thigh (2733), a fringe (2770) and a gauntlet (503), all in the armor's region.
        PaintedAtlas a;
        const uint8_t body = BodySurfacesOf(kAmazon).front().texture;
        const PaintedAtlas::Tones skin{{{170, 88, 46}, {140, 58, 25}, {177, 109, 69}, {188, 87, 62}, {156, 69, 32}}};
        a.Piece(541, 16, 16, 80, 80, body);
        a.Paint(16, 16, 48, 80, 4, skin);
        a.Paint(48, 16, 80, 80, 4, {{{142, 36, 35}, {63, 49, 55}, {144, 80, 64}, {137, 66, 106}, {59, 70, 40}}});
        a.Piece(2733, 96, 16, 160, 80, body);
        a.Paint(96, 16, 160, 80, 4, skin);
        a.Paint(112, 32, 136, 64, 4, {{{160, 90, 50}, {120, 50, 90}, {160, 90, 50}, {160, 90, 50}, {160, 90, 50}}});
        a.Piece(2770, 16, 96, 80, 160, body);
        a.Paint(16, 96, 80, 160, 4, {{{163, 134, 102}, {121, 116, 129}, {149, 69, 71}, {161, 106, 134}, {69, 44, 36}}});
        a.Piece(503, 96, 96, 160, 160, body);
        a.Paint(96, 96, 160, 160, 4, {{{87, 82, 79}, {70, 77, 79}, {113, 79, 61}, {100, 74, 73}, {99, 77, 64}}});
        a.Build(kAmazon);
        const std::vector<std::tuple<int, int, const char*>> places{
            {32, 48, "skin"}, {64, 48, "bikini"}, {104, 24, "skin"}, {124, 48, "tattoo"}, {48, 128, "hair"}, {128, 128, "armor"}};
        for (const auto& [x, y, key] : places) {
            CHECK(OwnerOfTexel(kAmazon, a.map, x, y) == FindCustomPart(kAmazon, key));
            for (const CustomPart& part : CustomPartsOf(kAmazon)) {
                const std::string painted(part.key);
                const std::array<uint8_t, 4> seen = a.Seen(kAmazon, Painted(0, {painted.c_str()}, blue), x, y);
                const std::array<uint8_t, 4> gone = a.Seen(kAmazon, Hidden(0, {painted.c_str()}), x, y);
                CHECK(painted == key ? ShadeOf(seen, blue) && gone[3] == 0 : seen == a.Texel(0, x, y) && gone == seen);
            }
        }
    }
    {
        // The Sorceress vanishing (79): hat, skirt and boots, each as black as the others, in the hat's region.
        PaintedAtlas a;
        a.Piece(79, 0, 0, 256, 256, BodySurfacesOf(kSorceress).front().texture);
        a.Paint(16, 16, 120, 88, 1, {{{124, 57, 39}, {124, 93, 87}, {113, 60, 77}, {143, 86, 45}, {122, 94, 100}}}); // hair
        a.Paint(136, 16, 250, 88, 1, {{{68, 59, 59}, {52, 39, 47}, {45, 44, 49}, {46, 44, 60}, {69, 28, 30}}});      // hat
        a.Paint(16, 170, 160, 250, 1, {{{71, 37, 63}, {46, 34, 42}, {51, 63, 60}, {43, 56, 77}, {108, 35, 47}}});    // skirt
        a.Paint(184, 170, 250, 250, 1, {{{68, 57, 55}, {51, 37, 44}, {44, 41, 47}, {46, 42, 58}, {67, 27, 28}}});    // boots
        a.Build(kSorceress);
        const CustomLook hatless = Hidden(0, {"hat", "hat_band"});
        for (const auto& [x, y, key] : {std::tuple{64, 48, "hair"}, std::tuple{80, 210, "dress"}, std::tuple{220, 210, "boots"}}) {
            CHECK(OwnerOfTexel(kSorceress, a.map, x, y) == FindCustomPart(kSorceress, key));
            CHECK(a.Seen(kSorceress, hatless, x, y) == a.Texel(0, x, y) && a.Seen(kSorceress, Hidden(0, {key}), x, y)[3] == 0);
        }
        CHECK(a.map.Pieces(152, 38) == (bit(kSorceress, "hat") | kBakedPiece) && a.map.Pieces(230, 70) == bit(kSorceress, "hat"));
        const std::array<uint8_t, 4> crown = a.Seen(kSorceress, hatless, 152, 38);
        CHECK(crown[3] == 255 && crown != a.Texel(0, 152, 38) && a.Seen(kSorceress, hatless, 230, 70)[3] == 0);
    }
    {
        // The Fighter dashing (1330), an arm (1301) and a ring (1360), smeared by speed, all in one of the armor's regions.
        PaintedAtlas a;
        const uint8_t body = BodySurfacesOf(kFighter).front().texture;
        const PaintedAtlas::Tones plate{{{120, 115, 109}, {58, 54, 44}, {91, 83, 24}, {59, 38, 44}, {103, 98, 92}}};
        const PaintedAtlas::Tones strap{{{118, 82, 58}, {57, 36, 33}, {67, 49, 18}, {56, 27, 31}, {81, 66, 52}}};
        a.Piece(1330, 16, 16, 176, 176, body);
        a.Paint(16, 16, 176, 176, 4, plate);
        a.Paint(24, 110, 64, 150, 4, {{{194, 190, 174}, {137, 72, 32}, {217, 171, 49}, {90, 86, 75}, {134, 135, 135}}});
        a.Paint(120, 110, 160, 150, 4, strap);
        a.Paint(88, 66, 98, 74, 4, {{{81, 104, 155}, {84, 72, 60}, {66, 99, 26}, {30, 59, 70}, {59, 60, 62}}});
        a.Piece(1301, 184, 16, 248, 80, body);
        a.Paint(184, 16, 216, 80, 4, plate);
        a.Paint(216, 16, 248, 80, 4, strap);
        a.Piece(1360, 184, 96, 248, 160, body);
        a.Paint(184, 96, 248, 160, 4, {{{250, 250, 250}, {250, 250, 250}, {250, 250, 250}, {250, 250, 250}, {250, 250, 250}}});
        a.Build(kFighter);
        const std::vector<std::tuple<int, int, const char*>> places{{40, 40, "armor"}, {44, 130, "trim"}, {140, 130, "leather"}, {93, 80, "crest"},
                                                                    {93, 70, "crest_accent"}, {200, 48, "armor"}, {232, 48, "leather"}};
        for (int preset = 0; preset < kNativeColorCount; ++preset) {
            for (const auto& [x, y, key] : places) {
                CHECK(OwnerOfTexel(kFighter, a.map, x, y) == FindCustomPart(kFighter, key));
                for (const CustomPart& part : CustomPartsOf(kFighter)) {
                    const std::string painted(part.key);
                    const std::array<uint8_t, 4> seen = a.Seen(kFighter, Painted(preset, {painted.c_str()}, blue), x, y);
                    CHECK(painted == key ? ShadeOf(seen, blue) : seen == a.Texel(preset, x, y));
                }
            }
            CustomLook plain = Hidden(preset, {"trim", "crest", "crest_accent"}); // what they are painted on is all there is under them
            plain.SetPartColor("armor", purple);
            plain.SetPartColor("shield", blue);
            for (const auto& [x, y] : {std::pair{44, 130}, std::pair{93, 80}, std::pair{93, 70}, std::pair{40, 40}}) {
                const std::array<uint8_t, 4> seen = a.Seen(kFighter, plain, x, y);
                CHECK(seen[3] == 255 && ShadeOf(seen, purple));
            }
            CHECK(a.Seen(kFighter, plain, 140, 130) == a.Texel(preset, 140, 130) && a.Seen(kFighter, plain, 216, 128) == a.Texel(preset, 216, 128));
        }
        CHECK(a.map.Pieces(216, 128) == kEffectPiece && a.Seen(kFighter, Hidden(0, {"leather"}), 232, 48)[3] == 0);
    }
}

// Issue #107, Sorceress: every pose's bodice, skirt and boots are their own parts, so hiding or painting the Hat, Hat
// Band, Bodice or Boots touches no other part's texel.
void TestSorceressPoses(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kSorceress;
    const CustomPart* hat = FindCustomPart(klass, "hat");
    const CustomPart* bodice = FindCustomPart(klass, "bodice");
    const CustomPart* dress = FindCustomPart(klass, "dress");
    const CustomPart* boots = FindCustomPart(klass, "boots");
    CHECK(hat && bodice && dress && boots);
    if (!hat || !bodice || !dress || !boots) return;
    const auto is_hat = [&](uint32_t id) { return std::find(hat->pieces.begin(), hat->pieces.end(), id) != hat->pieces.end(); };
    const auto clothes = [&](uint32_t id) { return bodice->OwnsPiece(id) || dress->OwnsPiece(id) || boots->OwnsPiece(id); };
    const auto not_clothes = [&](uint32_t id) { return !clothes(id); };
    const auto whole_body = [](uint32_t id) { return id == 78 || id == 79; }; // Teleport Evasion, checked by its anchors
    const PoseTexels hatless = LookInPoses(art, cpk, klass, clothes, not_clothes, Hidden(0, {"hat"}));
    CHECK(hatless.texels > 200000 && hatless.changed == 0);
    const PoseTexels bandless = LookInPoses(art, cpk, klass, clothes, not_clothes, Hidden(0, {"hat_band"}));
    CHECK(bandless.texels == hatless.texels && bandless.cleared * 1000 <= bandless.texels);
    const PoseTexels hats = LookInPoses(art, cpk, klass, is_hat, [&](uint32_t id) { return !is_hat(id); }, Hidden(0, {"hat", "hat_band"}));
    CHECK(hats.texels > 10000 && hats.cleared * 100 >= hats.texels * 99);

    // The Bodice is the cloth of its pieces, all of it, and at most the ring of texels its filtered edge samples.
    const auto torso = [&](uint32_t id) { return bodice->OwnsPiece(id); };
    const auto not_torso = [&](uint32_t id) { return !bodice->OwnsPiece(id); };
    const auto elsewhere = [&](uint32_t id) { return !bodice->OwnsPiece(id) && !whole_body(id); };
    const auto torso_or_whole = [&](uint32_t id) { return !elsewhere(id); };
    const PoseTexels bare = LookInPoses(art, cpk, klass, torso, not_torso, Hidden(0, {"bodice"}));
    CHECK(bare.region1 > 100000 && bare.region1_cleared == bare.region1 && bare.cleared_apart == 0);
    // Any other piece, the sash, bust and hand pieces outlined in the Bodice's region included, never follows it.
    for (const CustomLook& look : {Hidden(0, {"bodice"}), Painted(0, {"bodice"})}) {
        const PoseTexels others = LookInPoses(art, cpk, klass, elsewhere, torso_or_whole, look);
        CHECK(others.texels > 500000 && others.changed == 0);
    }

    // Boots hidden or painted: the legs, arms and faces keep every texel; every boot texel goes.
    const auto not_boots = [&](uint32_t id) { return !boots->OwnsPiece(id); };
    const auto barefoot = [&](uint32_t id) { return !boots->OwnsPiece(id) && !whole_body(id); };
    const auto booted = [&](uint32_t id) { return boots->OwnsPiece(id); };
    for (const CustomLook& look : {Hidden(0, {"boots"}), Painted(0, {"boots"})}) {
        const PoseTexels skin = LookInPoses(art, cpk, klass, barefoot, [&](uint32_t id) { return !barefoot(id); }, look);
        CHECK(skin.texels > 500000 && skin.changed == 0);
    }
    const PoseTexels unbooted = LookInPoses(art, cpk, klass, booted, not_boots, Hidden(0, {"boots"}));
    CHECK(unbooted.texels > 50000 && unbooted.cleared == unbooted.texels);
    const PoseTexels skirts = LookInPoses(art, cpk, klass, [&](uint32_t id) { return dress->OwnsPiece(id); },
                                          [&](uint32_t id) { return !dress->OwnsPiece(id); }, Hidden(0, {"dress"}));
    CHECK(skirts.texels > 100000 && skirts.cleared == skirts.texels);

    // The Hat's black outlines bodies, hands and sashes too: hidden or painted, it leaves every one of them.
    const auto hatless_piece = [&](uint32_t id) { return !is_hat(id) && !whole_body(id); };
    for (const CustomLook& look : {Hidden(0, {"hat"}), Painted(0, {"hat"})}) {
        const PoseTexels others = LookInPoses(art, cpk, klass, hatless_piece, [&](uint32_t id) { return !hatless_piece(id); }, look);
        CHECK(others.texels > 500000 && others.changed <= 50);
    }

    static const PoseAnchor kAnchors[] = {
        {0, 78, 1928, 92, "hair"}, {0, 78, 1938, 220, "skin"}, {0, 78, 1891, 185, "dress"}, {0, 78, 1934, 160, "bodice"},
        {0, 78, 1944, 146, "lace"}, {0, 78, 1951, 56, "hat"}, {0, 78, 1981, 79, "hat_band"}, {0, 78, 1999, 348, "boots"},
        {0, 78, 1916, 124, "accessories"}, {0, 79, 705, 887, "hair"}, {0, 79, 718, 989, "skin"}, {0, 79, 721, 1079, "dress"},
        {0, 79, 713, 946, "bodice"}, {0, 79, 729, 955, "lace"}, {0, 79, 767, 917, "hat"}, {0, 79, 796, 1069, "boots"},
    };
    CustomLook caster = Hidden(0, {"hat", "hat_band"}); // logs 079 and 085
    caster.SetPartColor("bodice", {0x06, 0x1D, 0x51});
    caster.SetPartColor("dress", {0x08, 0x23, 0x12});
    caster.SetPartColor("hair", {0x1B, 0x1B, 0x19});
    caster.SetPartColor("skin", {0x5F, 0x34, 0x17});
    CheckPoseAnchors(art, cpk, klass, kAnchors, {caster, Hidden(0, {"hat"}), Hidden(3, {"dress"})});
}

// Issue #107, Amazon: every feather pose (guard and block too) and the ponytail segments are whole pieces of their part,
// never the armour's.
void TestAmazonPoses(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kAmazon;
    const CustomPart* feather = FindCustomPart(klass, "feather");
    const CustomPart* hair = FindCustomPart(klass, "hair");
    CHECK(feather && hair);
    if (!feather || !hair) return;
    const auto feathers = [&](uint32_t id) { return feather->OwnsPiece(id); };
    const auto strands = [](uint32_t id) { return id >= 321 && id <= 325; };
    for (const auto& [pieces, owner] : {std::pair{std::function<bool(uint32_t)>(feathers), "feather"}, std::pair{std::function<bool(uint32_t)>(strands), "hair"}}) {
        const auto others = [&](uint32_t id) { return !pieces(id); };
        for (const char* other : {"armor", "skin", "bikini", "eye", owner == std::string_view("hair") ? "feather" : "hair"}) {
            CHECK(LookInPoses(art, cpk, klass, pieces, others, Hidden(0, {other})).changed == 0);
            CHECK(LookInPoses(art, cpk, klass, pieces, others, Painted(0, {other})).changed == 0);
        }
        const PoseTexels gone = LookInPoses(art, cpk, klass, pieces, others, Hidden(0, {owner}));
        CHECK(gone.texels > 2000 && gone.cleared == gone.texels);
    }

    // Standing, walking, running, guarding, jumping, hurt and dying: bikini, gauntlets, tattoo, skin and hair of every pose.
    static const PoseAnchor kAnchors[] = {
        {0, 527, 678, 438, "skin"}, {0, 527, 714, 500, "tattoo"}, {0, 565, 1071, 671, "skin"}, {0, 565, 1092, 551, "tattoo"},
        {0, 583, 410, 959, "skin"}, {0, 583, 455, 1019, "tattoo"}, {0, 674, 3969, 1402, "skin"},
        {0, 674, 3959, 1452, "tattoo"}, {0, 1080, 1656, 682, "skin"}, {0, 1080, 1619, 580, "tattoo"},
        {0, 1144, 1248, 1050, "skin"}, {0, 1144, 1300, 1099, "tattoo"}, {0, 1517, 1904, 520, "skin"},
        {0, 1517, 1904, 618, "tattoo"}, {0, 1592, 566, 2303, "skin"}, {0, 1592, 610, 2331, "tattoo"},
        {0, 2023, 3455, 342, "skin"}, {0, 2023, 3446, 271, "tattoo"}, {0, 2146, 2028, 257, "skin"},
        {0, 2146, 2080, 298, "tattoo"}, {0, 2540, 3928, 1928, "skin"}, {0, 2540, 3992, 1931, "tattoo"},
        {0, 2603, 3002, 1103, "skin"}, {0, 2603, 2985, 1000, "tattoo"}, {0, 2733, 2846, 921, "skin"},
        {0, 2733, 2837, 817, "tattoo"}, {0, 510, 3409, 2149, "skin"}, {0, 510, 3390, 2191, "bikini"},
        {0, 541, 1372, 2790, "skin"}, {0, 541, 1437, 2755, "bikini"}, {0, 584, 2219, 2835, "skin"},
        {0, 584, 2230, 2791, "bikini"}, {0, 665, 541, 3781, "skin"}, {0, 665, 569, 3800, "bikini"},
        {0, 1043, 3420, 2601, "skin"}, {0, 1043, 3442, 2553, "bikini"}, {0, 1092, 1616, 2171, "skin"},
        {0, 1092, 1628, 2201, "bikini"}, {0, 1135, 3528, 3686, "skin"}, {0, 1135, 3517, 3661, "bikini"},
        {0, 1504, 647, 1549, "skin"}, {0, 1504, 661, 1493, "bikini"}, {0, 1546, 1467, 3456, "skin"},
        {0, 1546, 1500, 3452, "bikini"}, {0, 1603, 3864, 69, "skin"}, {0, 1603, 3834, 109, "bikini"},
        {0, 2013, 3804, 870, "skin"}, {0, 2013, 3767, 813, "bikini"}, {0, 2101, 1750, 2215, "skin"},
        {0, 2101, 1710, 2243, "bikini"}, {0, 2176, 3670, 1636, "skin"}, {0, 2176, 3677, 1594, "bikini"},
        {0, 2560, 2375, 1951, "skin"}, {0, 2560, 2446, 1957, "bikini"}, {0, 2616, 1247, 3542, "skin"},
        {0, 2616, 1215, 3537, "bikini"}, {0, 2668, 953, 3447, "skin"}, {0, 2668, 1002, 3455, "bikini"},
        {0, 501, 1478, 3193, "skin"}, {0, 501, 1470, 3229, "armor"}, {0, 633, 1488, 2647, "skin"},
        {0, 633, 1486, 2689, "armor"}, {0, 695, 1507, 1461, "skin"}, {0, 695, 1529, 1498, "armor"},
        {0, 1051, 3085, 3035, "skin"}, {0, 1051, 3088, 3088, "armor"}, {0, 1119, 961, 2488, "skin"},
        {0, 1119, 950, 2538, "armor"}, {0, 1172, 2575, 3090, "skin"}, {0, 1172, 2592, 3136, "armor"},
        {0, 1543, 2862, 2868, "skin"}, {0, 1543, 2848, 2919, "armor"}, {0, 1591, 3534, 2530, "skin"},
        {0, 1591, 3570, 2578, "armor"}, {0, 2004, 3286, 2818, "skin"}, {0, 2004, 3281, 2856, "armor"},
        {0, 2092, 1509, 2264, "skin"}, {0, 2092, 1516, 2308, "armor"}, {0, 2175, 3115, 518, "skin"},
        {0, 2175, 3051, 547, "armor"}, {0, 2554, 1167, 1766, "skin"}, {0, 2554, 1151, 1798, "armor"},
        {0, 2644, 2570, 2919, "skin"}, {0, 2644, 2579, 2956, "armor"}, {0, 2689, 370, 3529, "skin"},
        {0, 2689, 385, 3564, "armor"}, {0, 2726, 1362, 3331, "skin"}, {0, 2726, 1365, 3363, "armor"},
        {0, 503, 500, 918, "armor"}, {0, 676, 3177, 447, "armor"}, {0, 1081, 3114, 2798, "armor"},
        {0, 1186, 681, 2780, "armor"}, {0, 1602, 874, 3031, "armor"}, {0, 2085, 3089, 3270, "armor"},
        {0, 2555, 980, 1265, "armor"}, {0, 2695, 1157, 3556, "armor"}, {0, 3011, 546, 3872, "armor"},
        {0, 2770, 2843, 2525, "hair"}, {0, 2773, 3715, 2554, "hair"}, {0, 2776, 446, 2712, "hair"}, {0, 669, 914, 490, "hair"},
        {0, 669, 853, 477, "skin"}, {0, 669, 852, 485, "armor"}, {0, 1098, 912, 269, "hair"}, {0, 1098, 927, 331, "skin"},
        {0, 1098, 974, 398, "armor"},
    };
    CustomLook log_085 = Hidden(1, {"feather"});
    log_085.SetPartColor("armor", {0x19, 0x19, 0xA4});
    log_085.SetPartColor("bikini", {0xAD, 0x27, 0x8B});
    log_085.SetPartColor("eye", {0x25, 0xAE, 0x10});
    log_085.SetPartColor("hair", {0xA3, 0x43, 0x1D});
    log_085.SetPartColor("skin", {0x8D, 0x4A, 0x1E});
    log_085.SetPartColor("tattoo", {0x25, 0x45, 0x0D});
    CustomLook log_079 = Hidden(1, {"feather"});
    log_079.SetPartColor("eye", {0x33, 0x50, 0xC4});
    log_079.SetPartColor("hair", {0x38, 0x1C, 0x11});
    log_079.SetPartColor("skin", {0x6D, 0x40, 0x22});
    log_079.SetPartColor("tattoo", {0x4C, 0x17, 0x0A});
    CheckPoseAnchors(art, cpk, klass, kAnchors, {log_085, log_079, Hidden(0, {"armor"}), Hidden(2, {"bikini", "hair"})});
    CheckEffectPieces(art, cpk, klass, [](uint32_t id) { return id == 656 || id == 2143; }, 5000);
}

// Issue #107, Dwarf: the somersault (260-265) is one drawing of the whole body. Its cape, beard, helmet, feathers and gear
// are told apart, and hidden they show the skin, for nothing is painted under them; the cape's own pieces go whole.
void TestDwarfPoses(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kDwarf;
    const auto curled = [](uint32_t id) { return id >= 260 && id <= 265; };
    const auto not_curled = [](uint32_t id) { return id < 260 || id > 265; };
    for (const CustomLook& look : {Hidden(0, {"cape"}), Painted(0, {"cape"}), Painted(0, {"skin"}, {0x96, 0x06, 0xB0})}) {
        const PoseTexels balls = LookInPoses(art, cpk, klass, curled, not_curled, look);
        CHECK(balls.texels > 500000 && balls.cleared == 0 && balls.changed > 50000 && balls.changed * 2 < balls.texels);
    }
    const PoseTexels plucked = LookInPoses(art, cpk, klass, curled, not_curled, Hidden(0, {"feather"}));
    CHECK(plucked.cleared > 10000 && plucked.changed > plucked.cleared); // the feathers past the body are cut out
    const auto cape = [](uint32_t id) { return id >= 800 && id <= 899; };
    const PoseTexels capes = LookInPoses(art, cpk, klass, cape, [&](uint32_t id) { return !cape(id); }, Hidden(0, {"cape"}));
    CHECK(capes.texels > 10000 && capes.cleared == capes.texels);

    static const PoseAnchor kAnchors[] = {
        {0, 260, 2598, 150, "beard"}, {0, 260, 2494, 77, "cape"}, {0, 260, 2489, 148, "skin"}, {0, 260, 2678, 138, "helmet"},
        {0, 260, 2600, 49, "feather"}, {0, 260, 2610, 312, "wrist_guards"}, {0, 260, 2431, 273, "belt"},
        {0, 261, 888, 1590, "beard"}, {0, 261, 851, 1385, "cape"}, {0, 261, 778, 1478, "skin"}, {0, 261, 991, 1576, "helmet"},
        {0, 261, 955, 1569, "feather"}, {0, 261, 839, 1662, "wrist_guards"}, {0, 261, 685, 1508, "belt"},
        {0, 262, 2255, 1297, "beard"}, {0, 262, 2298, 1091, "cape"}, {0, 262, 2102, 1150, "skin"},
        {0, 262, 2233, 1334, "feather"}, {0, 262, 2158, 1016, "belt"}, {0, 263, 1171, 1560, "beard"},
        {0, 263, 1316, 1570, "cape"}, {0, 263, 1195, 1406, "skin"}, {0, 263, 1199, 1610, "feather"},
        {0, 263, 1365, 1358, "belt"}, {0, 263, 1258, 1303, "boots"}, {0, 264, 1149, 1804, "beard"},
        {0, 264, 1259, 1983, "cape"}, {0, 264, 1237, 1762, "skin"}, {0, 264, 1282, 1689, "wrist_guards"},
        {0, 264, 1390, 1938, "belt"}, {0, 264, 1403, 1810, "boots"}, {0, 265, 2132, 54, "beard"}, {0, 265, 2076, 81, "cape"},
        {0, 265, 2149, 117, "skin"}, {0, 265, 2187, 24, "helmet"}, {0, 265, 2107, 22, "feather"},
        {0, 265, 2262, 131, "wrist_guards"}, {0, 265, 2287, 356, "belt"}, {0, 265, 2269, 265, "boots"},
        {0, 405, 1888, 3995, "skin"}, {0, 405, 1963, 3997, "wrist_guards"}, {0, 410, 2511, 2861, "skin"},
        {0, 410, 2603, 2883, "wrist_guards"}, {0, 411, 3139, 3011, "skin"}, {0, 411, 3231, 3043, "wrist_guards"},
        {0, 514, 2595, 2671, "skin"}, {0, 514, 2507, 2641, "wrist_guards"}, {0, 519, 450, 2555, "skin"},
        {0, 519, 363, 2539, "wrist_guards"}, {0, 544, 3511, 870, "skin"}, {0, 544, 3413, 895, "wrist_guards"},
        {0, 548, 1757, 2947, "skin"}, {0, 548, 1647, 2993, "wrist_guards"}, {0, 243, 3113, 4049, "belt"},
        {0, 305, 3602, 3520, "belt"}, {0, 542, 3251, 1246, "belt"}, {0, 201, 1543, 2766, "skin"}, {0, 201, 1572, 2830, "belt"},
        {0, 503, 131, 3145, "skin"}, {0, 503, 33, 3044, "belt"}, {0, 230, 1937, 3666, "skin"}, {0, 230, 1920, 3717, "boots"},
        {0, 247, 4000, 2347, "skin"}, {0, 247, 4065, 2360, "boots"}, {1, 171, 280, 231, "skin"}, {1, 171, 263, 307, "boots"},
        {1, 172, 946, 350, "skin"}, {1, 172, 919, 419, "boots"}, {1, 324, 951, 854, "skin"}, {1, 324, 939, 927, "boots"},
        {1, 511, 1800, 1388, "skin"}, {1, 511, 1780, 1437, "boots"}, {1, 362, 57, 870, "skin"},
        {1, 362, 63, 940, "wrist_guards"},
    };
    CustomLook jumper = Hidden(1, {"cape", "feather", "hammers"}); // logs 079 and 085
    jumper.SetPartColor("beard", {0x8F, 0x8C, 0x85});
    jumper.SetPartColor("skin", {0x96, 0x06, 0xB0});
    CustomLook dressed = jumper;
    dressed.SetPartHidden("cape", false);
    dressed.SetPartColor("cape", {0x20, 0x60, 0xD0});
    dressed.SetPartColor("helmet", {0xD0, 0xA0, 0x20});
    dressed.SetPartHidden("beard", true);
    CheckPoseAnchors(art, cpk, klass, kAnchors, {jumper, dressed, Hidden(0, {"boots", "belt", "wrist_guards"})});
    const std::set<uint32_t> effects{4, 5, 6, 62, 63, 276, 311, 370, 702, 703, 706, 710, 711, 712, 713, 714, 720, 721, 722, 723, 724, 730, 732, 734};
    CheckEffectPieces(art, cpk, klass, [&](uint32_t id) { return effects.contains(id); }, 100000);

    // The barrels' and bombs' blasts the Dwarf strikes are drawn with his atlas, from effect pieces alone: the game gives
    // them his native colours by itself, and no look has a part there.
    const std::optional<Mbs> game = ParseMbs(cpk.Read(*cpk.Find(GameModelName(klass))));
    CHECK(game && game->animations.size() > 619 && game->animations[619].name == "DWA_ATTACK_DUMMY");
    if (!game || game->animations.size() <= 619) return;
    size_t layers = 0;
    for (const size_t index : {size_t(316), size_t(319), size_t(320), size_t(572), size_t(619)}) {
        const MbsAnimation& animation = game->animations[index];
        for (size_t t = 0; t < animation.track_count; ++t) {
            const MbsTrack& track = game->tracks[animation.first_track + t];
            for (size_t f = 0; f < track.frame_count; ++f) {
                const MbsKey& key = game->keys[game->frames[track.first_frame + f].key];
                for (size_t l = 0; l < key.layer_count; ++l, ++layers) CHECK(effects.contains(game->layers[key.first_layer + l].id));
            }
        }
    }
    CHECK(layers > 0);
}

// Issue #107, Fighter: in the limbs and bodies smeared by speed (1300-1374) the armor, its trim, the leather and the crest
// each follow their own part; the rings, flashes and slashes keep their colours; the shield is a texture of its own.
void TestFighterPoses(CharacterArt& art, CpkArchive& cpk) {
    const auto effect = [](uint32_t id) {
        return (id >= 1360 && id <= 1365) || (id >= 1410 && id <= 1417) || id == 1420 || id == 1422 || id == 1423 || id == 1430;
    };
    const CharacterClass klass = CharacterClass::kFighter;
    CheckEffectPieces(art, cpk, klass, effect, 100000);

    const std::set<uint32_t> bodies{1311, 1330, 1331, 1332, 1333, 1334, 1335, 1370, 1371, 1372, 1373, 1374};
    const auto smear = [&](uint32_t id) { return id >= 1300 && id <= 1374 && !effect(id); };
    const auto limb = [&](uint32_t id) { return smear(id) && !bodies.contains(id); };
    const auto in = [&](const auto& pieces, const CustomLook& look) {
        return LookInPoses(art, cpk, klass, pieces, [&](uint32_t id) { return !pieces(id); }, look);
    };
    const PoseTexels armor = in(smear, Hidden(0, {"armor"})), leather = in(smear, Hidden(0, {"leather"}));
    const PoseTexels both = in(smear, Hidden(0, {"armor", "leather"}));
    CHECK(armor.cleared > 100000 && leather.cleared > 10000 && both.cleared == armor.cleared + leather.cleared);
    const PoseTexels bare = in(limb, Hidden(0, {"armor", "leather"}));
    CHECK(bare.texels > 50000 && bare.cleared * 100 >= bare.texels * 99);
    for (const char* part : {"trim", "crest", "crest_accent"}) {
        const PoseTexels painted = in(smear, Painted(0, {part})), hidden = in(smear, Hidden(0, {part}));
        CHECK(painted.changed > 1000 && painted.changed * 4 < painted.texels && hidden.cleared * 100 <= painted.changed);
        CHECK(in(limb, Painted(0, {part})).changed == 0);
    }
    for (const char* part : {"shield", "shield_accent", "sword", "helmet", "horns", "eye", "face"}) CHECK(in(smear, Painted(0, {part})).changed == 0);

    static const PoseAnchor kAnchors[] = {
        {0, 1300, 3652, 2274, "armor"}, {0, 1301, 438, 3550, "armor"}, {0, 1301, 395, 3538, "leather"},
        {0, 1302, 2629, 1365, "armor"}, {0, 1302, 2707, 1377, "leather"}, {0, 1304, 2183, 3207, "armor"},
        {0, 1304, 2219, 3137, "leather"}, {0, 1305, 434, 3446, "armor"}, {0, 1305, 392, 3427, "leather"},
        {0, 1313, 2821, 247, "armor"}, {0, 1314, 2533, 223, "armor"}, {0, 1314, 2656, 263, "leather"},
        {0, 1315, 3664, 1098, "armor"}, {0, 1316, 2371, 1099, "armor"}, {0, 1317, 3680, 439, "armor"},
        {0, 1317, 3732, 430, "leather"}, {0, 1318, 2996, 2995, "armor"}, {0, 1319, 3634, 194, "armor"},
        {0, 1322, 3824, 1115, "armor"}, {0, 1323, 3527, 375, "armor"}, {0, 1323, 3508, 280, "leather"},
        {0, 1336, 3742, 3355, "armor"}, {0, 1336, 3762, 3352, "leather"}, {0, 1340, 3648, 3387, "armor"},
        {0, 1340, 3623, 3361, "leather"}, {0, 1342, 2201, 3313, "armor"}, {0, 1342, 2186, 3266, "leather"},
        {0, 1343, 498, 3330, "armor"}, {0, 1344, 1365, 3520, "armor"}, {0, 1344, 1367, 3509, "leather"},
        {0, 1345, 3752, 3478, "armor"}, {0, 1345, 3737, 3452, "leather"}, {0, 1346, 3563, 3477, "armor"},
        {0, 1346, 3521, 3485, "leather"}, {0, 1347, 4058, 3066, "armor"}, {0, 1347, 4027, 3076, "leather"},
        {0, 1348, 1479, 2764, "armor"}, {0, 1348, 1465, 2768, "leather"}, {0, 1349, 217, 2282, "armor"},
        {0, 1349, 204, 2261, "leather"}, {0, 1351, 1749, 3475, "armor"}, {0, 1351, 1713, 3501, "leather"},
        {0, 1355, 311, 3315, "armor"}, {0, 1355, 277, 3288, "leather"}, {0, 1356, 2970, 3403, "armor"},
        {0, 1356, 3002, 3389, "leather"}, {0, 1311, 765, 106, "armor"}, {0, 1311, 603, 135, "trim"},
        {0, 1311, 840, 107, "leather"}, {0, 1311, 633, 123, "crest"}, {0, 1311, 682, 120, "crest_accent"},
        {0, 1330, 2890, 1194, "armor"}, {0, 1330, 2851, 1183, "trim"}, {0, 1330, 2913, 1221, "leather"},
        {0, 1330, 2845, 1214, "crest"}, {0, 1330, 2834, 1210, "crest_accent"}, {0, 1331, 1521, 1865, "armor"},
        {0, 1331, 1481, 1844, "trim"}, {0, 1331, 1545, 1893, "leather"}, {0, 1331, 1474, 1883, "crest"},
        {0, 1331, 1458, 1883, "crest_accent"}, {0, 1332, 1463, 1629, "armor"}, {0, 1332, 1514, 1636, "trim"},
        {0, 1332, 1580, 1685, "leather"}, {0, 1332, 1504, 1674, "crest"},
        {0, 1332, 1487, 1675, "crest_accent"}, {0, 1333, 606, 313, "armor"}, {0, 1333, 556, 294, "trim"},
        {0, 1333, 631, 343, "leather"}, {0, 1333, 543, 329, "crest"}, {0, 1333, 526, 328, "crest_accent"},
        {0, 1334, 1548, 1457, "armor"}, {0, 1334, 1483, 1440, "trim"}, {0, 1334, 1576, 1503, "leather"},
        {0, 1334, 1452, 1472, "crest"}, {0, 1334, 1435, 1471, "crest_accent"}, {0, 1335, 67, 2130, "armor"},
        {0, 1335, 100, 2055, "trim"}, {0, 1335, 28, 2139, "leather"}, {0, 1335, 49, 2082, "crest"},
        {0, 1335, 42, 2084, "crest_accent"}, {0, 1370, 2850, 1466, "armor"}, {0, 1370, 2811, 1455, "trim"},
        {0, 1370, 2873, 1493, "leather"}, {0, 1370, 2805, 1486, "crest"},
        {0, 1370, 2794, 1483, "crest_accent"}, {0, 1371, 2189, 538, "armor"}, {0, 1371, 2148, 517, "trim"},
        {0, 1371, 2213, 565, "leather"}, {0, 1371, 2142, 554, "crest"}, {0, 1371, 2127, 554, "crest_accent"},
        {0, 1372, 1922, 1718, "armor"}, {0, 1372, 1877, 1697, "trim"}, {0, 1372, 1944, 1745, "leather"},
        {0, 1372, 1869, 1736, "crest"}, {0, 1372, 1855, 1733, "crest_accent"}, {0, 1373, 865, 852, "armor"},
        {0, 1373, 816, 833, "trim"}, {0, 1373, 891, 883, "leather"}, {0, 1373, 803, 868, "crest"},
        {0, 1373, 787, 875, "crest_accent"}, {0, 1374, 1911, 1518, "armor"}, {0, 1374, 1847, 1500, "trim"},
        {0, 1374, 1940, 1563, "leather"}, {0, 1374, 1816, 1531, "crest"},
    };
    CustomLook knight = Painted(0, {"armor"}, {0x20, 0x60, 0xD0});
    knight.SetPartColor("shield", {0xC0, 0x20, 0x20});
    knight.SetPartColor("trim", {0xD0, 0xA0, 0x20});
    knight.SetPartColor("leather", {0x30, 0x80, 0x30});
    knight.SetPartColor("crest", {0x90, 0x30, 0xA0});
    knight.SetPartColor("crest_accent", {0x20, 0xB0, 0xB0});
    std::vector<CustomLook> looks{knight};
    for (int color = 0; color < kNativeColorCount; ++color) {
        CustomLook plain = Hidden(color, {"trim", "crest", "crest_accent"});
        plain.SetPartColor("armor", {0x20, 0x60, 0xD0});
        looks.push_back(plain);
    }
    looks.push_back(Hidden(0, {"armor"}));
    looks.push_back(Hidden(1, {"leather"}));
    CheckPoseAnchors(art, cpk, klass, kAnchors, looks);

    // The shield wears its own colour, whatever the armor's.
    const std::string shield = WeaponAtlasName(klass, WeaponTexturesOf(klass)[1]);
    const std::vector<uint8_t> pack = cpk.Read(*cpk.Find(shield));
    const std::optional<std::vector<uint8_t>> alone = CustomizeWeapon(pack, klass, 1, Painted(0, {"shield"}, {0xC0, 0x20, 0x20}));
    CHECK(alone && *alone != pack && CustomizeWeapon(pack, klass, 1, knight) == alone);
    CHECK(CustomizeWeapon(pack, klass, 1, Painted(0, {"armor", "trim", "leather", "crest"})) == pack);
}

// Issue #107, Elf and Wizard: parts over every kind of pose, and what the Wizard's magic draws from his atlas.
void TestElfPoses(CharacterArt& art, CpkArchive& cpk) {
    static const PoseAnchor kAnchors[] = {
        {0, 1500, 2508, 2310, "hood"}, {0, 1553, 2212, 3050, "hood"}, {0, 1593, 1928, 722, "hood"},
        {0, 1632, 163, 2969, "hood"}, {0, 1670, 3193, 1952, "hood"}, {0, 1710, 490, 2084, "hood"},
        {0, 0, 1771, 3233, "hair"}, {0, 20, 2393, 3118, "hair"}, {0, 41, 528, 3811, "hair"},
        {0, 56, 3977, 2028, "hair"}, {0, 75, 3083, 3752, "hair"}, {0, 95, 2984, 2363, "hair"},
        {0, 0, 1805, 3237, "skin"}, {0, 84, 24, 3595, "skin"}, {0, 554, 2687, 1072, "skin"},
        {0, 644, 2398, 308, "skin"}, {0, 734, 3882, 2892, "skin"}, {0, 796, 178, 2756, "skin"},
        {0, 0, 1788, 3261, "eye"}, {0, 16, 3644, 3348, "eye"}, {0, 18, 2830, 3253, "eye"},
        {0, 26, 1502, 3107, "eye"}, {0, 62, 1167, 3292, "eye"}, {0, 73, 2526, 3111, "eye"},
        {0, 1000, 452, 3174, "tunic"}, {0, 1024, 2775, 3025, "tunic"}, {0, 1043, 77, 2467, "tunic"},
        {0, 1061, 3817, 2668, "tunic"}, {0, 1077, 1707, 3086, "tunic"}, {0, 1093, 255, 2984, "tunic"},
        {0, 1001, 3011, 3002, "belt"}, {0, 1015, 1652, 2823, "belt"}, {0, 1030, 3328, 3321, "belt"},
        {0, 1052, 3362, 2143, "belt"}, {0, 1064, 2105, 3203, "belt"}, {0, 1080, 3579, 3733, "belt"},
        {0, 500, 3106, 2495, "collar"}, {0, 572, 3399, 391, "collar"}, {0, 643, 448, 2385, "collar"},
        {0, 679, 1667, 1001, "collar"}, {0, 732, 1366, 2722, "collar"}, {0, 785, 44, 2759, "collar"},
        {0, 510, 2551, 2903, "shorts"}, {0, 565, 3480, 2495, "shorts"}, {0, 631, 2682, 515, "shorts"},
        {0, 706, 648, 3026, "shorts"}, {0, 771, 3126, 274, "shorts"}, {0, 830, 3918, 390, "shorts"},
        {0, 502, 1591, 3803, "gloves"}, {0, 574, 1277, 3884, "gloves"}, {0, 617, 3816, 3754, "gloves"},
        {0, 694, 593, 3530, "gloves"}, {0, 778, 3250, 3221, "gloves"}, {0, 878, 1152, 3500, "gloves"},
        {0, 513, 3949, 2506, "laces"}, {0, 555, 686, 1334, "laces"}, {0, 609, 1054, 2981, "laces"},
        {0, 689, 2953, 1142, "laces"}, {0, 743, 2579, 1850, "laces"}, {0, 804, 2217, 2693, "laces"},
        {0, 508, 1600, 3252, "boots"}, {0, 556, 771, 3764, "boots"}, {0, 628, 2665, 1636, "boots"},
        {0, 700, 1454, 2322, "boots"}, {0, 759, 1971, 3447, "boots"}, {0, 828, 2296, 2461, "boots"},
        {0, 3000, 3988, 1035, "quiver"}, {0, 3011, 4031, 1330, "quiver"}, {0, 3022, 2323, 2667, "quiver"},
        {0, 3028, 1284, 1024, "quiver"}, {0, 3034, 3807, 3826, "quiver"}, {0, 3042, 1011, 3497, "quiver"},
        {0, 4000, 1543, 2228, "arrows"}, {0, 4001, 343, 2096, "arrows"}, {0, 4100, 2653, 2389, "arrows"},
        {0, 4101, 3659, 2304, "arrows"}, {0, 4200, 3044, 2313, "arrows"}, {0, 4201, 716, 2243, "arrows"},
        {0, 876, 2964, 3544, "skin"},
    };
    CustomLook bare = Hidden(1, {"hood", "quiver", "arrows"});
    bare.SetPartColor("skin", {0x96, 0x06, 0xB0});
    CheckPoseAnchors(art, cpk, CharacterClass::kElf, kAnchors, {bare, Hidden(0, {"tunic", "gloves"}), Hidden(3, {"boots", "shorts"})});
}

void TestWizardPoses(CharacterArt& art, CpkArchive& cpk) {
    static const PoseAnchor kAnchors[] = {
        {0, 503, 400, 2603, "robe"}, {0, 552, 3833, 1077, "robe"}, {0, 1501, 3807, 2542, "robe"},
        {0, 1577, 1380, 3183, "robe"}, {0, 2557, 3342, 531, "robe"}, {0, 2607, 1747, 1713, "robe"},
        {0, 500, 85, 2781, "hood"}, {0, 501, 526, 2309, "hood"}, {0, 502, 2576, 2699, "hood"},
        {0, 506, 3401, 3028, "hood"}, {0, 511, 353, 2493, "hood"}, {0, 573, 1412, 3334, "hood"},
        {0, 1503, 3549, 1014, "pendant"}, {0, 0, 3948, 3778, "hair"}, {0, 207, 1465, 1492, "hair"},
        {0, 226, 1106, 1913, "hair"}, {0, 241, 1985, 3010, "hair"}, {0, 260, 3233, 2241, "hair"},
        {0, 284, 266, 3645, "hair"}, {0, 0, 3968, 3814, "skin"}, {0, 5, 1088, 1276, "skin"},
        {0, 9, 2524, 4027, "skin"}, {0, 16, 3215, 3109, "skin"}, {0, 20, 1476, 2620, "skin"},
        {0, 24, 3007, 3974, "skin"}, {0, 1504, 800, 1206, "gloves"}, {0, 1528, 845, 4060, "gloves"},
        {0, 1555, 2906, 3905, "gloves"}, {0, 1568, 4048, 3803, "gloves"}, {0, 1585, 856, 3236, "gloves"},
        {0, 1803, 1770, 4001, "gloves"}, {0, 1001, 2964, 2461, "belt"}, {0, 1005, 1758, 1345, "belt"},
        {0, 1009, 1206, 4059, "belt"}, {0, 1013, 207, 2699, "belt"}, {0, 1018, 3248, 3231, "belt"},
        {0, 1023, 986, 2917, "belt"}, {0, 2000, 3780, 3559, "trousers"}, {0, 2017, 3160, 3233, "trousers"},
        {0, 2031, 2235, 2892, "trousers"}, {0, 2046, 3212, 2743, "trousers"},
        {0, 2061, 2243, 3281, "trousers"}, {0, 2074, 94, 2367, "trousers"}, {0, 2001, 3518, 2602, "boots"},
        {0, 2011, 955, 2795, "boots"}, {0, 2029, 630, 2430, "boots"}, {0, 2039, 171, 3310, "boots"},
        {0, 2053, 1479, 3830, "boots"}, {0, 2066, 85, 2985, "boots"},
    };
    CustomLook medivh{true, 1, {}}; // logs 079 and 085
    medivh.SetPartColor("belt", {0x2A, 0x2A, 0x2A});
    medivh.SetPartColor("boots", {0x19, 0x19, 0x19});
    medivh.SetPartColor("gloves", {0x4E, 0x49, 0x46});
    medivh.SetPartColor("hair", {0x1E, 0x14, 0x0A});
    medivh.SetPartColor("hood", {0x06, 0x30, 0x23});
    medivh.SetPartColor("pendant", {0x66, 0x0C, 0x0C});
    medivh.SetPartColor("robe", {0x06, 0x31, 0x1F});
    medivh.SetPartColor("skin", {0x80, 0x59, 0x2A});
    medivh.SetPartColor("trousers", {0x72, 0x2F, 0x0D});
    CustomLook hoodless = medivh;
    hoodless.SetPartHidden("hood", true);
    hoodless.SetPartHidden("pendant", true);
    CheckPoseAnchors(art, cpk, CharacterClass::kWizard, kAnchors, {medivh, hoodless, Hidden(0, {"robe"})});
    CheckEffectPieces(art, cpk, CharacterClass::kWizard, [](uint32_t id) { return id >= 1200 && id <= 1232; }, 100000);
}

// Issue #107: a thrown weapon is a texture of its own, customized as the one in the hands is.
void TestLostWeapons(CharacterArt& art, CpkArchive& cpk) {
    using enum CharacterClass;
    const EntryReader read = [&](const std::string& entry) {
        const CpkEntry* found = cpk.Find(entry);
        return found ? cpk.Read(*found) : std::vector<uint8_t>{};
    };
    for (const auto& [klass, key, lost] : {std::tuple{kFighter, "sword", 2}, std::tuple{kFighter, "shield", 3}, std::tuple{kAmazon, "axe", 1},
                                           std::tuple{kDwarf, "hammers", 1}}) {
        const std::vector<RegionMap>* maps = art.Regions(klass);
        CHECK(maps != nullptr);
        if (!maps) continue;
        const WeaponPack& pack = WeaponPacksOf(klass)[size_t(lost)];
        CHECK(pack.lost && WeaponPackName(klass, pack).ends_with("_LOST.FTX"));
        const std::vector<uint8_t> native = read(WeaponPackName(klass, pack));
        const std::optional<FtxSurface> before = ReadFtxSurface(native, 0);
        CHECK(before.has_value());
        if (!before) continue;
        for (const CustomLook& look : {Painted(1, {key}, {0x20, 0x60, 0xD0}), Hidden(1, {key})}) {
            std::vector<std::string> notes;
            std::string why;
            const std::optional<LookTextures> built = BuildLookTextures(read(NativeColorAtlas(klass, 1)), read, *maps, klass, look, false, notes, &why);
            CHECK(built && notes.empty() && built->weapons.size() == 2 && built->weapons[1].first == size_t(lost));
            if (!built || built->weapons.size() != 2) continue;
            const std::optional<FtxSurface> after = ReadFtxSurface(built->weapons[1].second, 0);
            CHECK(after && after->width() == before->width() && after->height() == before->height());
            if (!after) continue;
            const bool hidden = look.Find(key)->hidden;
            size_t own = 0, right = 0;
            for (int y = 0; y < before->height(); y += 3) {
                for (int x = 0; x < before->width(); x += 3) {
                    const std::array<uint8_t, 4> was = before->Texel(x, y), is = after->Texel(x, y);
                    if (was[3] < 200 || (WeaponAccentOf(klass, pack.weapon) && AccentWeight(was) > 0.0f)) continue;
                    ++own;
                    right += hidden ? is[3] == 0 : std::abs(int(is[3]) - int(was[3])) <= 8 && is != was;
                }
            }
            CHECK(own > 1000 && right * 100 >= own * 97);
        }
        CHECK(CustomizeWeapon(native, klass, pack.weapon, CustomLook{true, 1, {}}) == native);
    }
}

// For one class, every Selected Part and every base colour: Hidden clears the part's own texels on the atlas the game
// is served and nothing else; the preview changes; Shown again and Reset Part give back the native preview.
void TestEveryPartHides(CharacterArt& art, CpkArchive& cpk, CharacterClass klass) {
    {
        const std::vector<RegionMap>* maps = art.Regions(klass);
        CHECK(maps != nullptr);
        if (!maps) return;
        const std::span<const WeaponTexture> weapons = WeaponTexturesOf(klass);
        for (int color = 0; color < kNativeColorCount; ++color) {
            const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, color);
            const SpriteImage native = *art.Preview(klass, color);
            for (const CustomPart& part : CustomPartsOf(klass)) {
                const std::string key(part.key);
                const CustomLook hidden = Hidden(color, {key.c_str()});
                if (part.weapon >= 0) {
                    // On its own texture: the part's texels lose their alpha, the band's or the rest's stay.
                    const std::vector<uint8_t> pack = cpk.Read(*cpk.Find(WeaponAtlasName(klass, weapons[size_t(part.weapon)])));
                    const FtxSurface surface = *ReadFtxSurface(pack, 0);
                    const WeaponShader shader(klass, hidden, size_t(part.weapon), [&](int x, int y) { return surface.Texel(x, y); },
                                              surface.width(), surface.height());
                    const bool split = WeaponAccentOf(klass, size_t(part.weapon)) != nullptr;
                    size_t mine = 0, cleared = 0, others_changed = 0;
                    for (int y = 0; y < surface.height(); y += 3) {
                        for (int x = 0; x < surface.width(); x += 3) {
                            const std::array<uint8_t, 4> before = surface.Texel(x, y);
                            if (!before[3]) continue;
                            const float band = split ? AccentWeight(before) : 0.0f;
                            std::array<uint8_t, 4> after = before;
                            shader.Apply(after);
                            if (band == (part.accent ? 1.0f : 0.0f)) {
                                ++mine;
                                cleared += after[3] == 0;
                            } else if (band == (part.accent ? 0.0f : 1.0f)) {
                                others_changed += after != before;
                            }
                        }
                    }
                    CHECK(mine > 100 && cleared == mine && others_changed == 0);
                    CHECK(ChangeOnAtlas(klass, *maps, atlas, hidden, {}).outside_changed == 0); // the body keeps every texel
                    // A strong colour moves the part's texels and leaves the rest of the texture and the body.
                    const CustomLook strong = Painted(color, {key.c_str()}, {255, 0, 128});
                    const WeaponShader tint(klass, strong, size_t(part.weapon), [&](int x, int y) { return surface.Texel(x, y); },
                                            surface.width(), surface.height());
                    size_t tinted = 0, others_tinted = 0;
                    for (int y = 0; y < surface.height(); y += 3) {
                        for (int x = 0; x < surface.width(); x += 3) {
                            const std::array<uint8_t, 4> before = surface.Texel(x, y);
                            if (!before[3]) continue;
                            const float band = split ? AccentWeight(before) : 0.0f;
                            std::array<uint8_t, 4> after = before;
                            tint.Apply(after);
                            if (band == (part.accent ? 1.0f : 0.0f)) tinted += after != before;
                            else if (band == (part.accent ? 0.0f : 1.0f)) others_tinted += after != before;
                        }
                    }
                    CHECK(tinted * 10 >= mine * 9 && others_tinted == 0);
                    CHECK(ChangeOnAtlas(klass, *maps, atlas, strong, {}).outside_changed == 0);
                } else {
                    // A part with a head under it is painted as that bare head instead, one painted over the body as that body; every
                    // other texel goes transparent.
                    const AtlasChange change = ChangeOnAtlas(klass, *maps, atlas, hidden, {&part});
                    const size_t expected_cleared = part.bare_underlay.empty() ? change.inside - change.inside_baked : 0;
                    const bool repainted = klass == CharacterClass::kFighter && part.key == "helmet"; // TestFighterBareHead
                    CHECK(change.inside > 0 && (repainted || (change.inside_cleared == expected_cleared && change.outside_changed == 0)));
                    const AtlasChange tint = ChangeOnAtlas(klass, *maps, atlas, Painted(color, {key.c_str()}, {255, 0, 128}), {&part});
                    CHECK(tint.inside_changed * 10 >= tint.inside * 9 && tint.inside_cleared == 0 && tint.outside_changed == 0);
                }
                // The Fighter's face is drawn only under a lifted helmet, in poses the Appearance preview never shows.
                CHECK(part.key == "face" || art.CustomPreview(klass, color, hidden)->rgba != native.rgba);
                CustomLook shown = hidden;
                shown.SetPartHidden(key, false);
                CHECK(art.CustomPreview(klass, color, shown)->rgba == native.rgba);
                CustomLook reset = Painted(color, {key.c_str()}, {255, 0, 128});
                reset.SetPartHidden(key, true);
                reset.ResetPart(key);
                CHECK(reset.Find(key) == nullptr && art.CustomPreview(klass, color, reset)->rgba == native.rgba);
            }
        }
    }
    std::printf("Every selectable part hides: %zu parts of the %s\n", CustomPartsOf(klass).size(), std::string(ClassName(klass)).c_str());
}

// Texels some preset draws, and their owner, in one helmet sprite of the Fighter's atlas.
struct HornSpriteOwners {
    int width = 0, height = 0;
    std::vector<uint8_t> drawn;
    std::vector<const CustomPart*> owner;
};
HornSpriteOwners OwnersOfSprite(const RegionMap& map, const std::vector<FtxSurface>& presets, const HornSprite& sprite) {
    HornSpriteOwners owners;
    owners.width = sprite.x1 - sprite.x0;
    owners.height = sprite.y1 - sprite.y0;
    owners.drawn.assign(size_t(owners.width) * size_t(owners.height), 0);
    owners.owner.assign(owners.drawn.size(), nullptr);
    for (int y = 0; y < owners.height; ++y) {
        for (int x = 0; x < owners.width; ++x) {
            const size_t at = size_t(y) * size_t(owners.width) + size_t(x);
            for (const FtxSurface& preset : presets) owners.drawn[at] |= preset.Texel(sprite.x0 + x, sprite.y0 + y)[3] != 0;
            owners.owner[at] = OwnerOfTexel(CharacterClass::kFighter, map, sprite.x0 + x, sprite.y0 + y);
        }
    }
    return owners;
}

// 4-connected patches of drawn texels whose owner `in` accepts: their size, whether one holds a seed, and whether one
// touches a drawn texel `in` refuses.
struct Patch {
    size_t size = 0;
    bool seeded = false;
    bool touches_other = false;
};
template <typename In>
std::vector<Patch> Patches(const HornSpriteOwners& owners, In in, std::span<const HornCut> seeds) {
    std::vector<Patch> patches;
    std::vector<uint8_t> seen(owners.drawn.size(), 0);
    for (size_t start = 0; start < seen.size(); ++start) {
        if (seen[start] || !owners.drawn[start] || !in(owners.owner[start])) continue;
        std::vector<size_t> stack{start};
        seen[start] = 1;
        Patch patch;
        while (!stack.empty()) {
            const size_t at = stack.back();
            stack.pop_back();
            ++patch.size;
            const int x = int(at % size_t(owners.width)), y = int(at / size_t(owners.width));
            for (const HornCut& cut : seeds) patch.seeded |= cut.seed.x == x && cut.seed.y == y;
            const int sx[4] = {1, -1, 0, 0}, sy[4] = {0, 0, 1, -1};
            for (int d = 0; d < 4; ++d) {
                const int nx = x + sx[d], ny = y + sy[d];
                if (nx < 0 || ny < 0 || nx >= owners.width || ny >= owners.height) continue;
                const size_t next = size_t(ny) * size_t(owners.width) + size_t(nx);
                if (!owners.drawn[next]) continue;
                if (!in(owners.owner[next])) {
                    patch.touches_other = true;
                    continue;
                }
                if (seen[next]) continue;
                seen[next] = 1;
                stack.push_back(next);
            }
        }
        patches.push_back(patch);
    }
    return patches;
}

// Texels inside each helmet sprite that are the helmet's, read from the art: the dark back and neck guard, the visor,
// the inside of a fallen helmet and the sockets the horns sit in. Sprite rectangles as in fighter_horns.cpp.
struct HelmetAnchor {
    int x0, y0;
    std::vector<std::pair<int, int>> points;
};
const std::vector<HelmetAnchor>& HelmetAnchors() {
    static const std::vector<HelmetAnchor> anchors = {
        {372, 1856, {{95, 150}, {170, 150}, {132, 60}, {84, 128}}},     // #0
        {756, 1436, {{190, 80}, {140, 120}, {126, 92}}},                 // #2
        {2040, 288, {{95, 150}, {170, 150}, {132, 60}}},                 // #4
        {2268, 1668, {{60, 140}, {110, 60}, {50, 125}}},                 // #5
        {2436, 1412, {{60, 140}, {110, 60}, {50, 125}}},                 // #6
        {2464, 1140, {{95, 150}, {170, 150}, {132, 60}}},                // #7
        {2720, 0, {{30, 140}, {50, 170}, {100, 120}, {20, 120}}},        // #8
        {2764, 844, {{30, 140}, {50, 170}, {100, 120}, {20, 120}, {40, 116}}}, // #9
        {2924, 1868, {{150, 30}, {150, 100}, {112, 100}}},               // #10
        {2952, 256, {{130, 170}, {120, 110}}},                           // #11
        {3108, 1412, {{65, 125}, {110, 170}}},                           // #12
        {3352, 1140, {{60, 140}, {90, 60}, {56, 105}}},                  // #15
        {3496, 1608, {{50, 70}, {100, 90}}},                             // #16
        {3560, 844, {{75, 90}, {110, 60}}},                              // #17
        {3566, 256, {{80, 40}, {60, 130}}},                              // #18
        {3664, 0, {{40, 140}, {100, 80}, {40, 118}}},                    // #19
        {3844, 1608, {{90, 90}, {50, 120}}},                             // #20
    };
    return anchors;
}

// Helmet and Horns in one helmet sprite share no texel: every drawn texel is the horns', the helmet's or the eye's; each
// horn is one patch holding its seed; nothing of the helmet is left as a fragment; the helmet's own texels are never horn.
void CheckHornOwnership(const std::string& build, const RegionMap& map, const std::vector<FtxSurface>& presets) {
    const CustomPart* horns = FindCustomPart(CharacterClass::kFighter, "horns");
    const CustomPart* helmet = FindCustomPart(CharacterClass::kFighter, "helmet");
    const CustomPart* eye = FindCustomPart(CharacterClass::kFighter, "eye");
    const CustomPart* face = FindCustomPart(CharacterClass::kFighter, "face");
    const std::span<const HornSprite> sprites = FighterHornSprites();
    CHECK(sprites.size() == 17 && HelmetAnchors().size() == sprites.size());
    size_t skin_wrong = 0, horn_texels = 0, horn_patches = 0, horn_cuts = 0, foreign = 0, fragments = 0, stray = 0, anchors_wrong = 0;
    for (const HornSprite& sprite : sprites) {
        const HornSpriteOwners owners = OwnersOfSprite(map, presets, sprite);
        for (size_t at = 0; at < owners.drawn.size(); ++at) {
            if (!owners.drawn[at]) continue;
            foreign += owners.owner[at] != horns && owners.owner[at] != helmet && owners.owner[at] != eye && owners.owner[at] != face;
            horn_texels += owners.owner[at] == horns;
            const int x = sprite.x0 + int(at % size_t(owners.width)), y = sprite.y0 + int(at / size_t(owners.width));
            CHECK(std::popcount(map.Pieces(x, y)) <= 1);
        }
        for (const Patch& patch : Patches(owners, [&](const CustomPart* p) { return p == horns; }, sprite.horns)) {
            ++horn_patches;
            stray += !patch.seeded;
        }
        horn_cuts += sprite.horns.size();
        // A speck of the art's soft edge stands alone; one the cut made would lie against a horn.
        for (const Patch& patch : Patches(owners, [&](const CustomPart* p) { return p != horns; }, {})) {
            fragments += patch.size < 200 && patch.touches_other;
        }
        for (const HornCut& cut : sprite.horns) {
            CHECK(owners.owner[size_t(cut.seed.y) * size_t(owners.width) + size_t(cut.seed.x)] == horns);
        }
        // The skin seen through the visor, read from the art: nose, cheek and chin of the front helmets.
        static const std::vector<HelmetAnchor> skin = {{372, 1856, {{138, 113}, {136, 125}}}, {2040, 288, {{138, 113}, {136, 125}}},
                                                       {2464, 1140, {{138, 113}, {136, 125}}}, {2764, 844, {{100, 137}, {102, 147}}}};
        for (const HelmetAnchor& anchor : skin) {
            if (anchor.x0 != sprite.x0 || anchor.y0 != sprite.y0) continue;
            for (const auto& [x, y] : anchor.points) skin_wrong += owners.owner[size_t(y) * size_t(owners.width) + size_t(x)] != face;
        }
        for (const HelmetAnchor& anchor : HelmetAnchors()) {
            if (anchor.x0 != sprite.x0 || anchor.y0 != sprite.y0) continue;
            for (const auto& [x, y] : anchor.points) {
                const size_t at = size_t(y) * size_t(owners.width) + size_t(x);
                anchors_wrong += !owners.drawn[at] || owners.owner[at] != helmet;
            }
        }
    }
    std::printf("%s: horns %zu texels in %zu patches, foreign %zu, stray horn patches %zu, helmet fragments %zu, anchors wrong %zu, skin anchors wrong %zu\n",
                build.c_str(), horn_texels, horn_patches, foreign, stray, fragments, anchors_wrong, skin_wrong);
    CHECK(horn_texels > 60000 && horn_patches == horn_cuts && horn_cuts == 34 && foreign == 0 && stray == 0 && fragments == 0 && anchors_wrong == 0 && skin_wrong == 0);
}

size_t HelmetRuleProblems(const Mbs& model);

// The Helmet and Horns of every local build with the Fighter's art: atlases and models are compared by content, and each
// build learns its own ownership. Builds without local files are named.
struct LocalBuild {
    const char* name;
    std::vector<fs::path> archives;

    std::vector<fs::path> Missing() const {
        std::error_code ec;
        std::vector<fs::path> missing;
        for (const fs::path& archive : archives) {
            if (!fs::is_regular_file(archive, ec)) missing.push_back(archive);
        }
        return missing;
    }
    bool Present() const { return Missing().empty(); }
};

// The installed folder's archives when they are all here, else the research copy of the regional archive over the shared
// DRACRO.CPK (identical in every region, sha256 06dfa89f...: build/research/archaeology/meta/base_cpk_hashes.txt; the Fighter
// entries are in it, never in a regional archive), else the installed folder's, which names what is missing.
std::vector<fs::path> FirstComplete(const std::vector<std::vector<fs::path>>& candidates) {
    std::error_code ec;
    for (const std::vector<fs::path>& archives : candidates) {
        if (std::all_of(archives.begin(), archives.end(), [&](const fs::path& archive) { return fs::is_regular_file(archive, ec); })) return archives;
    }
    return candidates.front();
}

std::vector<LocalBuild> FighterHornBuilds(const fs::path& source_dir) {
    const fs::path prepared = source_dir / "game" / "prepared";
    const fs::path research = source_dir / "build" / "research" / "archaeology" / "data";
    const fs::path us101 = research / "RU101" / "DRACRO_US.CPK";
    const fs::path jp_base = prepared / "CUSA07001-1.00" / "DRACRO.CPK";
    const fs::path shared_base = FirstComplete({{jp_base}, {prepared / "v1.03" / "DRACRO.CPK"}})[0];
    return {
        {"CUSA10454 1.00 USA", {prepared / "v1.03" / "DRACRO_US.CPK", prepared / "v1.03" / "DRACRO.CPK"}},
        {"CUSA10454 1.01 USA", {us101, prepared / "v1.03" / "DRACRO.CPK"}},
        {"CUSA07001 1.00 Japan", {prepared / "CUSA07001-1.00" / "DRACRO.CPK"}},
        {"CUSA07001 1.02 Japan", FirstComplete({{prepared / "CUSA07001-1.02" / "DRACRO_PATCH_JP.CPK", prepared / "CUSA07001-1.02" / "DRACRO.CPK"},
                                                 {research / "JP102" / "DRACRO_PATCH_JP.CPK", jp_base}})},
        {"CUSA07001 1.03 Japan", FirstComplete({{prepared / "CUSA07001-1.03" / "DRACRO_PATCH_JP.CPK", prepared / "CUSA07001-1.03" / "DRACRO.CPK"},
                                                 {research / "JP103" / "DRACRO_PATCH_JP.CPK", jp_base}})},
        {"CUSA10209 1.00 Asia/Hong Kong", FirstComplete({{prepared / "CUSA10209-1.00" / "DRACRO_CK.CPK", prepared / "CUSA10209-1.00" / "DRACRO.CPK"},
                                                           {research / "HK100" / "DRACRO_CK.CPK", shared_base}})},
        {"CUSA10209 1.02 Asia/Hong Kong", {prepared / "CUSA10209-1.02" / "DRACRO_PATCH_CK.CPK", prepared / "CUSA10209-1.02" / "DRACRO.CPK"}},
        {"CUSA10487 1.03 Europe", {prepared / "CUSA10487-1.03" / "DRACRO_EU.CPK", prepared / "CUSA10487-1.03" / "DRACRO.CPK"}},
    };
}

void TestFighterHornBuild(const fs::path& base, const fs::path& source_dir, size_t index) {
    const LocalBuild build = FighterHornBuilds(source_dir)[index];
    if (!build.Present()) {
        std::printf("%s: REAL DATA UNAVAILABLE, Helmet/Horns not validated on real files\n", build.name);
        return;
    }
    const CharacterClass klass = CharacterClass::kFighter;
    std::vector<std::string> entries = {GameModelName(klass), "PLAYER/FIGHTER00_SELECT.MBS"};
    for (int color = 0; color < kNativeColorCount; ++color) entries.push_back(AtlasName(klass, color));
    {
        CharacterArtSources sources;
        sources.archives = build.archives;
        sources.cache_dir = base / "horn_builds" / std::to_string(index);
        fs::remove_all(sources.cache_dir);
        std::vector<std::unique_ptr<CpkArchive>> open;
        for (const fs::path& archive : build.archives) {
            open.push_back(std::make_unique<CpkArchive>());
            CHECK(open.back()->Open(archive));
        }
        std::vector<std::vector<uint8_t>> contents;
        std::set<std::string> suppliers;
        for (const std::string& entry : entries) {
            std::vector<uint8_t> bytes;
            for (size_t a = 0; a < open.size(); ++a) {
                if (const auto found = open[a]->Find(entry)) {
                    bytes = open[a]->Read(*found);
                    suppliers.insert(build.archives[a].filename().string());
                    break;
                }
            }
            CHECK(!bytes.empty());
            contents.push_back(std::move(bytes));
        }
        std::string supplied;
        for (const std::string& name : suppliers) supplied += (supplied.empty() ? "" : " + ") + name;
        std::printf("%s: Fighter entries from %s\n", build.name, supplied.c_str());
        uint64_t hash = 0;
        for (const std::vector<uint8_t>& bytes : contents) hash = hash * 31 + Fnv1a(bytes);
        std::printf("%s: Fighter model and atlases %016llx\n", build.name, static_cast<unsigned long long>(hash));
        CharacterArt art(sources);
        const std::vector<RegionMap>* maps = art.Regions(klass);
        CHECK(maps != nullptr);
        if (!maps) return;
        std::vector<FtxSurface> presets;
        for (int color = 0; color < kNativeColorCount; ++color) presets.push_back(*ReadFtxSurface(contents[size_t(2 + color)], 0));
        CheckHornOwnership(build.name, maps->front(), presets);
        const std::optional<Mbs> model = ParseMbs(contents.front());
        const size_t rule_problems = model ? HelmetRuleProblems(*model) : 1;
        std::printf("%s: helmet sprite rules %s\n", build.name, rule_problems ? "DO NOT match the model" : "match the model");
        CHECK(rule_problems == 0);
        const std::optional<std::vector<uint8_t>> with_copies = FighterModelWithHelmetCopies(contents.front());
        size_t copied_atlases = 0;
        for (int color = 0; color < kNativeColorCount; ++color) {
            std::vector<uint8_t> pack = contents[size_t(2 + color)];
            copied_atlases += AddHelmetCopies(pack);
        }
        const size_t off_head = model ? OffHeadHelmetLayers(*model).size() : 0;
        std::printf("%s: helmet copies %s, %zu off-head helmet records, %zu atlases copied\n", build.name, with_copies ? "made" : "NOT made",
                    off_head, copied_atlases);
        CHECK(with_copies && off_head == 65 && copied_atlases == size_t(kNativeColorCount));
    }
}

std::string HornCoverageRow(const LocalBuild& build) {
    std::string evidence;
    const std::vector<fs::path> missing = build.Missing();
    for (const fs::path& archive : missing.empty() ? build.archives : missing) {
        evidence += (evidence.empty() ? "" : "+") + archive.filename().string();
    }
    return std::string("HORNS_COVERAGE|") + build.name + "|" + (missing.empty() ? "REAL" : "REAL DATA UNAVAILABLE") + "|" + evidence;
}

bool StrictRegionalRequested() {
    const char* value = std::getenv("DCP_STRICT_REGIONAL");
    return value && *value && std::strcmp(value, "0") != 0;
}

// The coverage contract: all eight supported builds are listed, the reference build (CUSA10454 1.00) must have real files,
// every other build with real files is tested on them (a failure there fails), and the rest are reported as unavailable.
// DCP_STRICT_REGIONAL=1 (tools\test.ps1 -StrictRegional) requires real files for every build.
void TestFighterHornCoverage(const fs::path& source_dir) {
    const std::vector<LocalBuild> builds = FighterHornBuilds(source_dir);
    CHECK(builds.size() == 8);
    CHECK(!builds.empty() && std::string(builds.front().name) == "CUSA10454 1.00 USA" && builds.front().Present());
    for (const LocalBuild& build : builds) std::printf("%s\n", HornCoverageRow(build).c_str());
    if (StrictRegionalRequested()) {
        for (const LocalBuild& build : builds) CHECK(build.Present());
    }
}

void TestFighterHornBuildDiscovery(const fs::path& base) {
    const fs::path root = base / "horn_discovery";
    const auto touch = [](const fs::path& file) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << 'x';
    };
    const auto find = [&](const char* name) {
        for (const LocalBuild& build : FighterHornBuilds(root)) {
            if (std::string(build.name) == name) return build;
        }
        return LocalBuild{name, {}};
    };
    const fs::path prepared = root / "game" / "prepared";
    const fs::path research = root / "build" / "research" / "archaeology" / "data";
    CHECK(FighterHornBuilds(root).size() == 8);
    for (const LocalBuild& build : FighterHornBuilds(root)) CHECK(!build.Present() && !build.Missing().empty());

    touch(prepared / "CUSA07001-1.00" / "DRACRO.CPK");
    touch(research / "JP102" / "DRACRO_PATCH_JP.CPK");
    CHECK(find("CUSA07001 1.00 Japan").Present());
    LocalBuild jp102 = find("CUSA07001 1.02 Japan");
    CHECK(jp102.Present() && jp102.archives.size() == 2 && jp102.archives[0] == research / "JP102" / "DRACRO_PATCH_JP.CPK" &&
          jp102.archives[1] == prepared / "CUSA07001-1.00" / "DRACRO.CPK");
    LocalBuild jp103 = find("CUSA07001 1.03 Japan");
    CHECK(!jp103.Present() && jp103.Missing().size() == 2 && jp103.archives[0] == prepared / "CUSA07001-1.03" / "DRACRO_PATCH_JP.CPK");

    touch(prepared / "CUSA07001-1.02" / "DRACRO_PATCH_JP.CPK");
    touch(prepared / "CUSA07001-1.02" / "DRACRO.CPK");
    jp102 = find("CUSA07001 1.02 Japan");
    CHECK(jp102.Present() && jp102.archives[0] == prepared / "CUSA07001-1.02" / "DRACRO_PATCH_JP.CPK");

    LocalBuild hk = find("CUSA10209 1.00 Asia/Hong Kong");
    CHECK(!hk.Present() && hk.Missing().size() == 2);
    touch(research / "HK100" / "DRACRO_CK.CPK");
    hk = find("CUSA10209 1.00 Asia/Hong Kong");
    CHECK(hk.Present() && hk.archives[0] == research / "HK100" / "DRACRO_CK.CPK" && hk.archives[1] == prepared / "CUSA07001-1.00" / "DRACRO.CPK");
    LocalBuild hk102 = find("CUSA10209 1.02 Asia/Hong Kong");
    CHECK(!hk102.Present() && hk102.Missing().size() == 2);
    LocalBuild europe = find("CUSA10487 1.03 Europe");
    CHECK(!europe.Present() && europe.Missing().size() == 2);

    CHECK(HornCoverageRow(hk).rfind("HORNS_COVERAGE|CUSA10209 1.00 Asia/Hong Kong|REAL|DRACRO_CK.CPK+DRACRO.CPK", 0) == 0);
    CHECK(HornCoverageRow(hk102) == "HORNS_COVERAGE|CUSA10209 1.02 Asia/Hong Kong|REAL DATA UNAVAILABLE|DRACRO_PATCH_CK.CPK+DRACRO.CPK");
    CHECK(HornCoverageRow(europe) == "HORNS_COVERAGE|CUSA10487 1.03 Europe|REAL DATA UNAVAILABLE|DRACRO_EU.CPK+DRACRO.CPK");

    const fs::path other = base / "horn_discovery_usa_base";
    touch(other / "build" / "research" / "archaeology" / "data" / "HK100" / "DRACRO_CK.CPK");
    touch(other / "game" / "prepared" / "v1.03" / "DRACRO.CPK");
    for (const LocalBuild& build : FighterHornBuilds(other)) {
        if (std::string(build.name) == "CUSA10209 1.00 Asia/Hong Kong") {
            CHECK(build.Present() && build.archives[1] == other / "game" / "prepared" / "v1.03" / "DRACRO.CPK");
        }
    }
    CHECK(!FighterHornBuilds(other).front().Present());
    CHECK(FighterHornBuilds(root).size() == SupportedBuilds().size());
}

// Helmet and Horns through the preview and the served atlas, in every Base Color: hiding, colouring, Random and Reset
// Part of one touch nothing of the other, the eye or the rest of the knight.
void TestFighterHelmetAndHorns(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kFighter;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const std::vector<RegionMap>& maps = *art.Regions(klass);
    const CustomPart* horns = FindCustomPart(klass, "horns");
    const CustomPart* helmet = FindCustomPart(klass, "helmet");
    const CustomPart* face = FindCustomPart(klass, "face");
    const auto owner_at = [&](const SpriteImage& image, size_t p) -> const CustomPart* {
        if (image.layer[p] == kNoLayer || image.texture[p] != 0) return nullptr;
        const RegionMap& map = maps.front();
        return OwnerOfTexel(klass, map, int(image.texel[p] % uint32_t(map.width)), int(image.texel[p] / uint32_t(map.width)));
    };
    // The preview filters like the game: a pixel blends the 2x2 texels around its sample point, so a pixel next to a part
    // is reached by it even when its nearest texel is another part's.
    const auto reaches = [&](const SpriteImage& image, size_t p, const CustomPart* part) {
        if (image.layer[p] == kNoLayer || image.texture[p] != 0) return false;
        const RegionMap& map = maps.front();
        const int x = int(image.texel[p] % uint32_t(map.width)), y = int(image.texel[p] / uint32_t(map.width));
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (OwnerOfTexel(klass, map, x + dx, y + dy) == part) return true;
            }
        }
        return false;
    };
    // Every drawn texel the pixel's filter reads is the part's: hidden, such a pixel has nothing left to show.
    const auto samples_only = [&](const SpriteImage& image, size_t p, const CustomPart* part) {
        if (image.layer[p] == kNoLayer || image.texture[p] != 0) return false;
        const RegionMap& map = maps.front();
        const int x = int(image.texel[p] % uint32_t(map.width)), y = int(image.texel[p] / uint32_t(map.width));
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const CustomPart* owner = OwnerOfTexel(klass, map, x + dx, y + dy);
                if (owner && owner != part) return false;
            }
        }
        return true;
    };
    std::mt19937 random(11);
    for (int color = 0; color < kNativeColorCount; ++color) {
        const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, color);
        const SpriteImage native = *art.Preview(klass, color);
        size_t horn_pixels = 0, helmet_pixels = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (native.rgba[p * 4 + 3] == 0) continue;
            horn_pixels += owner_at(native, p) == horns;
            helmet_pixels += owner_at(native, p) == helmet;
        }
        CHECK(horn_pixels > 1500 && helmet_pixels > 1500);
        // Pixels the part reaches, widened by the filter's reach in the image (its soft edge over other layers or nothing).
        const auto footprint = [&](const SpriteImage& a, const SpriteImage& b, const CustomPart* part) {
            std::vector<uint8_t> mask(a.layer.size(), 0);
            for (size_t p = 0; p < a.layer.size(); ++p) {
                if (!reaches(a, p, part) && !reaches(b, p, part)) continue;
                const int x = int(p % size_t(a.width)), y = int(p / size_t(a.width));
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (x + dx >= 0 && y + dy >= 0 && x + dx < a.width && y + dy < a.height) mask[size_t(y + dy) * size_t(a.width) + size_t(x + dx)] = 1;
                    }
                }
            }
            return mask;
        };
        const auto changed = [&](const SpriteImage& after) {
            std::vector<uint8_t> mask(after.layer.size(), 0);
            // Compared premultiplied: a pixel the filter leaves all but transparent shows no colour. A part seen through an all
            // but opaque layer over it moves the pixel by a level or two of rounding.
            for (size_t p = 0; p < after.layer.size(); ++p) {
                int delta = std::abs(int(native.rgba[p * 4 + 3]) - int(after.rgba[p * 4 + 3]));
                for (int c = 0; c < 3; ++c) {
                    delta = std::max(delta, std::abs(int(native.rgba[p * 4 + c]) * native.rgba[p * 4 + 3] - int(after.rgba[p * 4 + c]) * after.rgba[p * 4 + 3]) / 255);
                }
                mask[p] = delta > 2;
            }
            return mask;
        };
        for (const CustomPart* part : {horns, helmet, face}) {
            const std::string key(part->key);
            const SpriteImage hidden = *art.CustomPreview(klass, color, Hidden(color, {key.c_str()}));
            const SpriteImage painted = *art.CustomPreview(klass, color, Painted(color, {key.c_str()}, {230, 40, 200}));
            CustomLook rolled{true, uint8_t(color), {}};
            rolled.SetPartColor(key, NextRandomColor(random, std::nullopt));
            const SpriteImage randomized = *art.CustomPreview(klass, color, rolled);
            const std::vector<uint8_t> by_hide = changed(hidden), by_paint = changed(painted), by_random = changed(randomized);
            const std::vector<uint8_t> near_part = footprint(native, hidden, part);
            // A pixel the part does not draw, even through a translucent layer over it, changes under none of its looks: what
            // one look changes, hiding changes too, but for the part's own filtered edge.
            size_t own = 0, own_hidden = 0, own_painted = 0, left = 0, hide_only = 0, paint_only = 0, random_only = 0;
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (owner_at(native, p) == part && native.rgba[p * 4 + 3] != 0) {
                    ++own;
                    own_hidden += by_hide[p];
                    own_painted += by_paint[p];
                }
                left += hidden.rgba[p * 4 + 3] != 0 && samples_only(hidden, p, part);
                if (near_part[p]) continue;
                hide_only += by_hide[p] && !by_paint[p];
                paint_only += by_paint[p] && !by_hide[p];
                random_only += by_random[p] && !by_hide[p];
            }
            std::printf("Fighter %s colour %d: %zu pixels, hidden %zu, painted %zu; hidden leaves %zu; outside the part: hide %zu, paint %zu, random %zu\n",
                        key.c_str(), color, own, own_hidden, own_painted, left, hide_only, paint_only, random_only);
            // The hidden helmet's sprites show the bare head instead, which TestFighterBareHead checks.
            const bool repainted = part == helmet;
            CHECK(own > (part == face ? 40u : 1500u) && own_painted * 100 >= own * 90 && (repainted || (left == 0 && hide_only == 0)) &&
                  paint_only == 0 && random_only == 0);
            for (const CustomLook& look : {Hidden(color, {key.c_str()}), Painted(color, {key.c_str()}, {230, 40, 200}), rolled}) {
                if (repainted && look.parts.front().hidden) continue;
                const AtlasChange change = ChangeOnAtlas(klass, maps, atlas, look, {part});
                CHECK(change.inside > 0 && change.inside_changed * 100 >= change.inside * 90 && change.outside_changed == 0);
            }
            CustomLook reset = Hidden(color, {key.c_str()});
            reset.SetPartColor(key, {1, 2, 3});
            reset.ResetPart(key);
            CHECK(art.CustomPreview(klass, color, reset)->rgba == native.rgba);
            CHECK(ChangeOnAtlas(klass, maps, atlas, reset, {}).outside_changed == 0);
        }
        // On the atlas, the face hidden changes no texel of the helmet's, nor the horns hidden any of the helmet's or eye's.
        for (const char* key : {"face", "horns"}) {
            const AtlasChange change = ChangeOnAtlas(klass, maps, atlas, Hidden(color, {key}), {FindCustomPart(klass, key)});
            CHECK(change.inside > 0 && change.inside_cleared == change.inside && change.outside_changed == 0);
        }
        // The horns hidden leave the eye; the helmet hidden repaints its visor with the bare head.
        const SpriteImage hornless = *art.CustomPreview(klass, color, Hidden(color, {"horns"}));
        size_t kept_wrong = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            const CustomPart* owner = owner_at(native, p);
            if (owner && owner->key == "eye" && !reaches(native, p, horns) && !reaches(native, p, helmet)) {
                kept_wrong += std::memcmp(&native.rgba[p * 4], &hornless.rgba[p * 4], 4) != 0;
            }
        }
        CHECK(kept_wrong == 0);
    }
    for (const char* key : {"horns", "helmet"}) {
        CheckServedLook(art, cpk, klass, *select, Hidden(0, {key}));
        CheckServedLook(art, cpk, klass, *select, Painted(3, {key}, {40, 220, 90}));
    }
}

AtlasRect SourceRectOf(const Mbs& model, const MbsLayer& layer, int width, int height) {
    const MbsQuad& quad = model.sources[layer.source];
    AtlasRect rect{1 << 30, 1 << 30, -(1 << 30), -(1 << 30)};
    for (const MbsPoint& c : quad.corners) {
        rect.x0 = std::min(rect.x0, int(std::lround(c.x * float(width))));
        rect.x1 = std::max(rect.x1, int(std::lround(c.x * float(width))));
        rect.y0 = std::min(rect.y0, int(std::lround(c.y * float(height))));
        rect.y1 = std::max(rect.y1, int(std::lround(c.y * float(height))));
    }
    return rect;
}

// The helmet sprite table against a model: every helmet sprite has a rule over its exact atlas rectangle, every bare-head
// layer is a bare-head sprite of the model, and no other sprite shares a rectangle the rules repaint or clear.
size_t HelmetRuleProblems(const Mbs& model) {
    constexpr int kAtlasSize = 4096;
    std::map<uint32_t, std::set<std::tuple<int, int, int, int>>> rects;
    for (const MbsLayer& layer : model.layers) {
        if (layer.texture != 0) continue;
        const AtlasRect r = SourceRectOf(model, layer, kAtlasSize, kAtlasSize);
        rects[layer.id].insert({r.x0, r.y0, r.x1, r.y1});
    }
    const std::span<const HelmetSpriteRule> rules = FighterHelmetSprites();
    const auto rule_of = [&](uint32_t id) {
        return std::find_if(rules.begin(), rules.end(), [&](const HelmetSpriteRule& r) { return r.id == id; });
    };
    size_t problems = 0;
    for (const auto& [id, shapes] : rects) {
        if (id < 1100 || id >= 1200) continue;
        problems += rule_of(id) == rules.end();
    }
    for (const HelmetSpriteRule& rule : rules) {
        const auto found = rects.find(rule.id);
        problems += found == rects.end() || found->second.size() != 1 ||
                    *found->second.begin() != std::tuple{rule.rect.x0, rule.rect.y0, rule.rect.x1, rule.rect.y1};
        problems += (rule.kind == HelmetSprite::kBareHead) == rule.layers.empty();
        for (const BareHeadLayer& layer : rule.layers) {
            bool bare_sprite = false;
            for (const auto& [id, shapes] : rects) {
                bare_sprite |= id >= 1200 && id < 1300 && shapes.count({layer.source.x0, layer.source.y0, layer.source.x1, layer.source.y1});
            }
            problems += !bare_sprite;
        }
        for (const auto& [id, shapes] : rects) {
            if (id == rule.id) continue;
            for (const auto& [x0, y0, x1, y1] : shapes) problems += x0 < rule.rect.x1 && rule.rect.x0 < x1 && y0 < rule.rect.y1 && rule.rect.y0 < y1;
        }
    }
    return problems;
}

// The frame each track of an animation draws at every tick: tracks run on their own clocks.
std::vector<std::vector<std::pair<size_t, size_t>>> AnimationTicks(const Mbs& model, size_t animation) {
    const MbsAnimation& anim = model.animations[animation];
    long length = 0;
    for (size_t t = 0; t < anim.track_count; ++t) {
        const MbsTrack& run = model.tracks[anim.first_track + t];
        long sum = 0;
        for (size_t f = 0; f < run.frame_count; ++f) sum += model.frames[run.first_frame + f].duration;
        length = std::max(length, sum);
    }
    std::vector<std::vector<std::pair<size_t, size_t>>> ticks;
    for (long tick = 0; tick < length; ++tick) {
        std::vector<std::pair<size_t, size_t>> frames;
        for (size_t t = 0; t < anim.track_count; ++t) {
            const MbsTrack& run = model.tracks[anim.first_track + t];
            if (!run.frame_count) continue;
            long end = 0;
            size_t f = 0;
            while (f + 1 < run.frame_count && tick >= (end += model.frames[run.first_frame + f].duration)) ++f;
            frames.emplace_back(t, f);
        }
        ticks.push_back(std::move(frames));
    }
    return ticks;
}

// One tick of an animation: every track at its own frame, drawn in track order.
SpriteImage RenderTick(const Mbs& model, size_t animation, const std::vector<std::pair<size_t, size_t>>& frames,
                       const std::array<const FtxSurface*, 16>& textures, float scale) {
    SpriteImage out;
    std::vector<float> color;
    for (const auto& [t, f] : frames) {
        const MbsTrack& run = model.tracks[model.animations[animation].first_track + t];
        const MbsKey& key = model.keys[model.frames[run.first_frame + f].key];
        SpriteRequest request;
        request.mbs = &model;
        request.animation = animation;
        request.frame = f;
        request.scale = scale;
        request.textures = textures;
        request.visible = [&](uint32_t layer) { return layer >= key.first_layer && layer < key.first_layer + key.layer_count; };
        const SpriteImage image = RenderSprite(request);
        if (out.rgba.empty()) {
            out = image;
            std::fill(out.layer.begin(), out.layer.end(), kNoLayer);
            color.assign(image.rgba.size(), 0.0f);
        }
        for (size_t p = 0; p < image.layer.size(); ++p) {
            const float alpha = image.rgba[p * 4 + 3] / 255.0f;
            for (size_t c = 0; c < 3; ++c) color[p * 4 + c] = image.rgba[p * 4 + c] / 255.0f * alpha + color[p * 4 + c] * (1.0f - alpha);
            color[p * 4 + 3] = alpha + color[p * 4 + 3] * (1.0f - alpha);
            if (image.layer[p] != kNoLayer) out.layer[p] = image.layer[p];
        }
    }
    for (size_t p = 0; p < out.layer.size(); ++p) {
        const float alpha = std::clamp(color[p * 4 + 3], 0.0f, 1.0f);
        out.rgba[p * 4 + 3] = uint8_t(std::lround(alpha * 255.0f));
        for (size_t c = 0; c < 3; ++c) {
            out.rgba[p * 4 + c] = uint8_t(alpha > 0 ? std::lround(std::clamp(color[p * 4 + c] / alpha, 0.0f, 1.0f) * 255.0f) : 0);
        }
    }
    return out;
}

// Every tick of every animation with the helmet hidden, by what the drawn helmet records sample in the hidden atlas.
struct HelmetTicks {
    long total = 0, official_head = 0, game_head = 0, no_head = 0, off_head_hidden = 0, visor_cleared = 0, helmet_visible = 0,
         duplicate = 0, conflicts = 0;
};
HelmetTicks CountHelmetTicks(const Mbs& model, const std::set<uint32_t>& off_head, const FtxSurface& hidden) {
    std::map<uint16_t, bool> shows;
    for (const MbsLayer& layer : model.layers) {
        if (layer.id < 1100 || layer.id >= 1200 || shows.count(layer.source)) continue;
        const AtlasRect r = SourceRectOf(model, layer, hidden.width(), hidden.height());
        bool any = false;
        for (int y = r.y0; y < r.y1 && !any; ++y) {
            for (int x = r.x0; x < r.x1 && !any; ++x) any = hidden.Texel(x, y)[3] != 0;
        }
        shows[layer.source] = any;
    }
    std::map<uint32_t, HelmetSprite> kind;
    for (const HelmetSpriteRule& rule : FighterHelmetSprites()) kind[rule.id] = rule.kind;
    HelmetTicks ticks;
    std::set<uint32_t> on_head;
    for (size_t a = 0; a < model.animations.size(); ++a) {
        for (const auto& frames : AnimationTicks(model, a)) {
            ++ticks.total;
            std::vector<const MbsKey*> keys;
            for (const auto& [t, f] : frames) keys.push_back(&model.keys[model.frames[model.tracks[model.animations[a].first_track + t].first_frame + f].key]);
            bool bare = false, off = false, visible = false, cleared = false, two_heads = false, any_head = false;
            for (const MbsKey* key : keys) {
                for (uint32_t i = 0; i < key->layer_count; ++i) {
                    const uint32_t id = model.layers[key->first_layer + i].id;
                    bare |= id >= 1200 && id < 1300;
                }
            }
            for (const MbsKey* key : keys) {
                std::set<uint32_t> heads;
                bool body = false;
                for (uint32_t i = 0; i < key->layer_count; ++i) {
                    const uint32_t id = model.layers[key->first_layer + i].id;
                    body |= id < 1100 || (id >= 1300 && id < 3000);
                }
                for (uint32_t i = 0; i < key->layer_count; ++i) {
                    const uint32_t layer = key->first_layer + i;
                    const MbsLayer& record = model.layers[layer];
                    if (record.id < 1100 || record.id >= 1200) continue;
                    const bool sampled = shows[record.source];
                    if (body && !bare) on_head.insert(layer);
                    if (off_head.count(layer)) {
                        off = true;
                        visible |= sampled;
                    } else if (kind[record.id] == HelmetSprite::kBareHead) {
                        if (sampled) heads.insert(record.id);
                    } else {
                        cleared = true;
                        visible |= sampled;
                    }
                }
                two_heads |= heads.size() > 1; // one body, one head; a second body drawn by another track has its own
                any_head |= !heads.empty();
            }
            ticks.official_head += !bare && any_head;
            ticks.game_head += bare;
            ticks.no_head += !bare && !any_head;
            ticks.off_head_hidden += off;
            ticks.visor_cleared += cleared;
            ticks.helmet_visible += visible;
            ticks.duplicate += (bare && any_head) || two_heads;
        }
    }
    for (const uint32_t layer : off_head) ticks.conflicts += on_head.count(layer);
    return ticks;
}

// Helmet Hidden shows the Fighter's own bare head: the helmet sprites he wears are repainted with the game's bare-head
// sprites of the same Base Color, under the horns and through the Face's own look, in the preview, the served atlas and
// the gameplay poses alike. Visor pieces and helmets off the head go, nothing else of the atlas changes.
void TestFighterBareHead(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kFighter;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    const std::optional<Mbs> game = ParseMbs(cpk.Read(*cpk.Find(GameModelName(klass))));
    CHECK(select && game && art.Regions(klass));
    if (!select || !game || !art.Regions(klass)) return;
    const std::vector<RegionMap>& maps = *art.Regions(klass);
    const RegionMap& map = maps.front();
    const CustomPart* helmet = FindCustomPart(klass, "helmet");
    const CustomPart* horns = FindCustomPart(klass, "horns");
    const std::span<const HelmetSpriteRule> rules = FighterHelmetSprites();
    CHECK(HelmetRuleProblems(*game) == 0);
    const auto rule_of = [&](uint32_t id) -> const HelmetSpriteRule* {
        for (const HelmetSpriteRule& rule : rules) {
            if (rule.id == id) return &rule;
        }
        return nullptr;
    };
    const auto kinds = [&](HelmetSprite kind) {
        std::set<uint32_t> ids;
        for (const HelmetSpriteRule& rule : rules) {
            if (rule.kind == kind) ids.insert(rule.id);
        }
        return ids;
    };
    CHECK((kinds(HelmetSprite::kBareHead) == std::set<uint32_t>{1100, 1101, 1102, 1103, 1105, 1107, 1110, 1113, 1115, 1120, 1122, 1127}));
    CHECK((kinds(HelmetSprite::kClear) == std::set<uint32_t>{1104, 1106, 1111, 1116, 1117, 1118, 1130, 1132, 1134, 1135}));

    const auto is_horn = [&](int x, int y) { return OwnerOfTexel(klass, map, x, y) == horns; };
    std::array<std::array<double, 3>, kNativeColorCount> head_means{};
    for (int color = 0; color < kNativeColorCount; ++color) {
        const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, color);
        const FtxSurface& surface = atlas.surfaces.front();
        const auto read = [&](int x, int y) { return surface.Texel(x, y); };
        const LookShader bare(klass, Hidden(color, {"helmet"}), map, read);
        const LookShader bald(klass, Hidden(color, {"helmet", "horns"}), map, read);
        CustomLook dyed = Hidden(color, {"helmet"});
        dyed.SetPartColor("face", {40, 220, 90});
        dyed.SetPartColor("helmet", {230, 20, 20});
        const LookShader green(klass, dyed, map, read);
        size_t head = 0, green_head = 0, red_head = 0, metal_left = 0, horns_drawn = 0, horns_kept = 0, horns_gone = 0, cleared_wrong = 0,
               outside_changed = 0;
        double sum[3] = {}, weight = 0.0;
        for (const HelmetSpriteRule& rule : rules) {
            for (int y = rule.rect.y0; y < rule.rect.y1; ++y) {
                for (int x = rule.rect.x0; x < rule.rect.x1; ++x) {
                    const std::array<uint8_t, 4> before = surface.Texel(x, y);
                    std::array<uint8_t, 4> shown = before, bald_texel = before, dyed_texel = before;
                    bare.ApplyAt(x, y, shown);
                    if (rule.kind == HelmetSprite::kClear) {
                        cleared_wrong += shown[3] != 0;
                        continue;
                    }
                    bald.ApplyAt(x, y, bald_texel);
                    green.ApplyAt(x, y, dyed_texel);
                    const bool horn = is_horn(x, y);
                    if (horn && before[3] == 255) {
                        ++horns_drawn;
                        horns_kept += shown == before;
                        horns_gone += bald_texel != before;
                    }
                    // Where the head is opaque its outline can match the metal's colour exactly; elsewhere the metal must be gone.
                    metal_left += !horn && before[3] == 255 && bald_texel[3] != 255 && OwnerOfTexel(klass, map, x, y) == helmet && shown == before;
                    if (horn || bald_texel[3] < 200) continue;
                    ++head;
                    green_head += dyed_texel[1] > dyed_texel[0] + 30 && dyed_texel[1] > dyed_texel[2] + 30;
                    red_head += dyed_texel[0] > dyed_texel[1] + 60 && dyed_texel[0] > dyed_texel[2] + 60;
                    if (rule.id == 1100) {
                        for (int c = 0; c < 3; ++c) sum[c] += bald_texel[size_t(c)];
                        weight += 1.0;
                    }
                }
            }
        }
        for (int y = 1; y < map.height; y += 3) {
            for (int x = 1; x < map.width; x += 3) {
                if (std::any_of(rules.begin(), rules.end(), [&](const HelmetSpriteRule& r) { return r.rect.Contains(x, y); })) continue;
                const std::array<uint8_t, 4> before = surface.Texel(x, y);
                std::array<uint8_t, 4> after = before;
                bare.ApplyAt(x, y, after);
                // The helmet's own texels next to its sprites, which filtering reaches, are cleared as before.
                outside_changed += after != before && OwnerOfTexel(klass, map, x, y) != helmet;
            }
        }
        for (int c = 0; c < 3; ++c) head_means[size_t(color)][size_t(c)] = weight > 0.0 ? sum[c] / weight : 0.0;
        // The colour of the game's own bare head in this Base Color, read from its face sprite.
        double face_sum[3] = {}, face_weight = 0.0;
        for (const BareHeadLayer& layer : rule_of(1100)->layers) {
            for (int y = layer.source.y0; y < layer.source.y1; ++y) {
                for (int x = layer.source.x0; x < layer.source.x1; ++x) {
                    const std::array<uint8_t, 4> t = surface.Texel(x, y);
                    if (t[3] < 200) continue;
                    for (int c = 0; c < 3; ++c) face_sum[c] += t[size_t(c)];
                    face_weight += 1.0;
                }
            }
        }
        double off = 0.0;
        for (int c = 0; c < 3; ++c) off = std::max(off, std::abs(face_sum[c] / face_weight - head_means[size_t(color)][size_t(c)]));
        std::printf("Fighter bare head colour %d: %zu head texels (green with Face dyed %zu, red %zu), metal left %zu, horns %zu kept %zu gone when "
                    "hidden %zu, cleared wrong %zu, outside changed %zu, off the game's bare head by %.1f\n",
                    color, head, green_head, red_head, metal_left, horns_drawn, horns_kept, horns_gone, cleared_wrong, outside_changed, off);
        CHECK(head > 50000 && green_head * 100 >= head * 95 && red_head == 0 && metal_left == 0);
        CHECK(horns_drawn > 50000 && horns_kept == horns_drawn && horns_gone == horns_drawn);
        CHECK(cleared_wrong == 0 && outside_changed == 0 && off < 30.0);

        // The preview's select pose wears helmet 1100: hidden, the head shows where it was; shown, the native preview is back.
        const SpriteImage native = *art.Preview(klass, color);
        const SpriteImage hidden = *art.CustomPreview(klass, color, Hidden(color, {"helmet"}));
        CustomLook shown_again = Hidden(color, {"helmet"});
        shown_again.SetPartHidden("helmet", false);
        CHECK(art.CustomPreview(klass, color, shown_again)->rgba == native.rgba);
        size_t helmet_pixels = 0, head_pixels = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            const bool on_1100 = native.layer[p] != kNoLayer && select->layers[native.layer[p]].id == 1100;
            helmet_pixels += on_1100 && native.rgba[p * 4 + 3] != 0;
            head_pixels += hidden.layer[p] != kNoLayer && select->layers[hidden.layer[p]].id == 1100 && hidden.rgba[p * 4 + 3] != 0;
        }
        std::printf("Fighter preview colour %d: helmet %zu pixels, bare head and horns %zu\n", color, helmet_pixels, head_pixels);
        CHECK(helmet_pixels > 3000 && head_pixels * 100 >= helmet_pixels * 50);
    }
    double spread = 0.0;
    for (int a = 0; a < kNativeColorCount; ++a) {
        for (int b = 0; b < kNativeColorCount; ++b) {
            for (int c = 0; c < 3; ++c) spread = std::max(spread, std::abs(head_means[size_t(a)][size_t(c)] - head_means[size_t(b)][size_t(c)]));
        }
    }
    CHECK(spread > 20.0); // each Base Color draws its own head

    // Gameplay poses, each track alone: the repainted sprite draws a head where the helmet was, it is the frame's only
    // head, and none of the helmet's own texels is left in it.
    struct Pose {
        const char* animation;
        size_t frame;
    };
    const Pose poses[] = {{"IDLE", 0}, {"MOVE_2", 0}, {"RUN_2", 0}, {"RUN_2", 1}, {"ATTACK_1", 0}, {"KNOCKBACK", 0}, {"BLOWDOWN_4", 0},
                          {"DIE", 0},  {"JUMP_2", 0}, {"TURN_1", 1}, {"FT_UI_DRINK_1", 3}};
    for (const int color : {0, 3}) {
        const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, color);
        for (const Pose& pose : poses) {
            const SpriteImage before = RenderGamePose(cpk, maps, klass, *game, pose.animation, pose.frame, CustomLook{true, uint8_t(color), {}}, 0);
            const SpriteImage after = RenderGamePose(cpk, maps, klass, *game, pose.animation, pose.frame, Hidden(color, {"helmet"}), 0);
            std::set<uint32_t> heads;
            size_t bare_layers = 0;
            double bx = 0, by = 0, ax = 0, ay = 0;
            size_t helmet_pixels = 0, head_pixels = 0, residue = 0;
            for (size_t p = 0; p < before.layer.size(); ++p) {
                if (before.layer[p] != kNoLayer) {
                    const uint32_t id = game->layers[before.layer[p]].id;
                    const HelmetSpriteRule* rule = rule_of(id);
                    if (rule && rule->kind == HelmetSprite::kBareHead) {
                        heads.insert(id);
                        if (before.rgba[p * 4 + 3]) {
                            ++helmet_pixels;
                            bx += double(p % size_t(before.width));
                            by += double(p / size_t(before.width));
                        }
                    }
                    bare_layers += id >= 1200 && id < 1300;
                }
                if (after.layer[p] == kNoLayer || !after.rgba[p * 4 + 3]) continue;
                const HelmetSpriteRule* rule = rule_of(game->layers[after.layer[p]].id);
                if (!rule || rule->kind != HelmetSprite::kBareHead) continue;
                ++head_pixels;
                ax += double(p % size_t(after.width));
                ay += double(p / size_t(after.width));
                const int tx = int(after.texel[p] % uint32_t(map.width)), ty = int(after.texel[p] / uint32_t(map.width));
                const std::array<uint8_t, 4> drawn = atlas.surfaces.front().Texel(tx, ty);
                residue += OwnerOfTexel(klass, map, tx, ty) == helmet && drawn[3] == 255 &&
                           std::memcmp(&before.rgba[p * 4], &after.rgba[p * 4], 4) == 0 && before.layer[p] == after.layer[p];
            }
            const double distance = helmet_pixels && head_pixels ? std::hypot(ax / double(head_pixels) - bx / double(helmet_pixels),
                                                                              ay / double(head_pixels) - by / double(helmet_pixels))
                                                                 : 1e9;
            std::printf("Fighter pose %s f%zu colour %d: helmet sprite %u, %zu helmet pixels, %zu head pixels, centres %.1f apart, residue %zu\n",
                        pose.animation, pose.frame, color, heads.empty() ? 0u : *heads.begin(), helmet_pixels, head_pixels, distance, residue);
            CHECK(heads.size() == 1 && bare_layers == 0 && head_pixels * 100 >= helmet_pixels * 30 && distance < 30.0 && residue * 100 <= head_pixels);
        }
    }
    CheckServedLook(art, cpk, klass, *select, Hidden(0, {"helmet"}));
    CheckServedLook(art, cpk, klass, *select, Hidden(2, {"helmet", "horns"}));
    CustomLook dyed = Hidden(4, {"helmet"});
    dyed.SetPartColor("face", {40, 220, 90});
    CheckServedLook(art, cpk, klass, *select, dyed);
}

// Helmet Hidden in every animation: the helmets the model draws off the head (held, dropped, flying) sample copies that the
// hidden atlas leaves empty, so the bare head shows once and no helmet shows anywhere; every other Fighter draws as before.
void TestFighterHelmetContexts(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kFighter;
    const std::vector<uint8_t> bytes = cpk.Read(*cpk.Find(GameModelName(klass)));
    const std::optional<Mbs> original = ParseMbs(bytes);
    const std::optional<std::vector<uint8_t>> patched_bytes = FighterModelWithHelmetCopies(bytes);
    const std::optional<Mbs> patched = patched_bytes ? ParseMbs(*patched_bytes) : std::nullopt;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(original && patched && select && art.Regions(klass));
    if (!original || !patched || !select || !art.Regions(klass)) return;
    const std::vector<RegionMap>& maps = *art.Regions(klass);
    const std::vector<uint32_t> off_list = OffHeadHelmetLayers(*original);
    const std::set<uint32_t> off_head(off_list.begin(), off_list.end());
    const std::span<const HelmetCopy> copies = FighterHelmetCopies();
    std::set<uint32_t> copied;
    for (const HelmetCopy& copy : copies) copied.insert(copy.id);

    // Only the off-head records of the copied sprites move, each to its sprite's copy, moved by whole blocks.
    CHECK(patched->sources.size() == original->sources.size() + copies.size() && patched->layers.size() == original->layers.size() &&
          patched->keys.size() == original->keys.size() && patched->frames.size() == original->frames.size());
    size_t moved = 0, wrong_move = 0;
    for (size_t i = 0; i < original->layers.size(); ++i) {
        const MbsLayer& a = original->layers[i];
        const MbsLayer& b = patched->layers[i];
        const bool should = off_head.count(uint32_t(i)) && copied.count(a.id);
        moved += a.source != b.source;
        wrong_move += (a.source != b.source) != should || a.id != b.id || a.color != b.color || a.destination != b.destination || a.texture != b.texture;
        if (!should) continue;
        const HelmetCopy& copy = *std::find_if(copies.begin(), copies.end(), [&](const HelmetCopy& c) { return c.id == a.id; });
        const AtlasRect from = SourceRectOf(*original, a, 4096, 4096), to = SourceRectOf(*patched, b, 4096, 4096);
        wrong_move += to.x0 != from.x0 + copy.dx || to.y0 != from.y0 + copy.dy || to.x1 != from.x1 + copy.dx || to.y1 != from.y1 + copy.dy;
    }
    std::printf("Fighter helmet contexts: %zu off-head helmet records, %zu moved to copies, %zu wrong\n", off_head.size(), moved, wrong_move);
    CHECK(off_head.size() == 65 && moved == 39 && wrong_move == 0);

    // Each copy lands where neither model samples and no preset draws, and carries its sprite's texels exactly.
    std::vector<AtlasRect> sampled;
    for (const Mbs* model : {&*original, &*select}) {
        for (const MbsLayer& layer : model->layers) {
            if (layer.texture == 0) sampled.push_back(SourceRectOf(*model, layer, 4096, 4096));
        }
    }
    for (int color = 0; color < kNativeColorCount; ++color) {
        std::vector<uint8_t> pack = cpk.Read(*cpk.Find(AtlasName(klass, color)));
        const FtxSurface before = *ReadFtxSurface(pack, 0);
        CHECK(AddHelmetCopies(pack));
        const FtxSurface after = *ReadFtxSurface(pack, 0);
        size_t occupied = 0, differ = 0, outside = 0;
        for (const HelmetCopy& copy : copies) {
            const HelmetSpriteRule& rule = *std::find_if(FighterHelmetSprites().begin(), FighterHelmetSprites().end(),
                                                         [&](const HelmetSpriteRule& r) { return r.id == copy.id; });
            const AtlasRect from = HelmetCopySource(rule);
            const AtlasRect to{from.x0 + copy.dx, from.y0 + copy.dy, from.x1 + copy.dx, from.y1 + copy.dy};
            for (const AtlasRect& r : sampled) occupied += r.x0 < to.x1 && to.x0 < r.x1 && r.y0 < to.y1 && to.y0 < r.y1;
            for (int y = from.y0; y < from.y1; ++y) {
                for (int x = from.x0; x < from.x1; ++x) {
                    occupied += before.Texel(x + copy.dx, y + copy.dy)[3] != 0;
                    differ += after.Texel(x + copy.dx, y + copy.dy) != before.Texel(x, y);
                }
            }
        }
        for (int y = 0; y < 4096; y += 7) {
            for (int x = 0; x < 4096; x += 7) {
                const bool in_copy = std::any_of(copies.begin(), copies.end(), [&](const HelmetCopy& copy) {
                    const HelmetSpriteRule& rule = *std::find_if(FighterHelmetSprites().begin(), FighterHelmetSprites().end(),
                                                                 [&](const HelmetSpriteRule& r) { return r.id == copy.id; });
                    const AtlasRect from = HelmetCopySource(rule);
                    return AtlasRect{from.x0 + copy.dx, from.y0 + copy.dy, from.x1 + copy.dx, from.y1 + copy.dy}.Contains(x, y);
                });
                outside += !in_copy && after.Texel(x, y) != before.Texel(x, y);
            }
        }
        CHECK(occupied == 0 && differ == 0 && outside == 0);
    }

    // Every tick of every animation, for several looks with the helmet hidden.
    for (const int color : {0, 3}) {
        for (const int variant : {0, 1, 2}) {
            CustomLook look = Hidden(color, {"helmet"});
            if (variant == 1) look.SetPartHidden("horns", true);
            if (variant == 2) look.SetPartColor("face", {40, 220, 90});
            const std::vector<uint8_t> native = cpk.Read(*cpk.Find(AtlasName(klass, color)));
            const std::optional<std::vector<uint8_t>> pack = CustomizeAtlas(native, maps, klass, look);
            CHECK(pack.has_value());
            if (!pack) continue;
            const HelmetTicks ticks = CountHelmetTicks(*patched, off_head, *ReadFtxSurface(*pack, 0));
            std::printf("Fighter helmet hidden, colour %d look %d: %ld ticks, official bare head %ld, game's bare head %ld, no head %ld; "
                        "off-head helmet transparent %ld, visor pieces cleared %ld; helmet visible %ld, duplicate heads %ld, conflicts %ld\n",
                        color, variant, ticks.total, ticks.official_head, ticks.game_head, ticks.no_head, ticks.off_head_hidden, ticks.visor_cleared,
                        ticks.helmet_visible, ticks.duplicate, ticks.conflicts);
            CHECK(ticks.total == ticks.official_head + ticks.game_head + ticks.no_head);
            CHECK(ticks.helmet_visible == 0 && ticks.duplicate == 0 && ticks.conflicts == 0 && ticks.official_head > ticks.game_head);
        }
    }

    // Rendered tick by tick: every animation that draws 1101, on the head or off it, and the poses around it.
    std::set<std::string> animations = {"IDLE_A", "IDLE_B", "WAKE_B", "BLOWDOWN_B_3", "BLOWDOWN_B_4", "BLOWDOWN_B_5", "BLOWDOWN_KNOCKBACK_B",
                                        "DIE_B", "DIE", "BLOWDOWN_4", "MOVE_2", "RUN_2", "JUMP_3", "ATTACK_1", "ATTACK_5_END"};
    for (const MbsAnimation& animation : original->animations) {
        const bool variant = animation.name.size() > 2 && animation.name[1] == '_' &&
                             (animation.name[0] == 'K' || animation.name[0] == 'T' || animation.name[0] == 'S');
        if (variant) continue;
        for (size_t t = 0; t < animation.track_count; ++t) {
            const MbsTrack& run = original->tracks[animation.first_track + t];
            for (size_t f = 0; f < run.frame_count; ++f) {
                const MbsKey& key = original->keys[original->frames[run.first_frame + f].key];
                for (uint32_t i = 0; i < key.layer_count; ++i) {
                    if (original->layers[key.first_layer + i].id == 1101) animations.insert(animation.name);
                }
            }
        }
    }
    std::map<uint32_t, HelmetSprite> kind;
    for (const HelmetSpriteRule& rule : FighterHelmetSprites()) kind[rule.id] = rule.kind;
    const std::vector<uint8_t> native_pack = cpk.Read(*cpk.Find(AtlasName(klass, 0)));
    std::vector<uint8_t> copied_pack = native_pack;
    CHECK(AddHelmetCopies(copied_pack));
    const std::optional<std::vector<uint8_t>> hidden_pack = CustomizeAtlas(native_pack, maps, klass, Hidden(0, {"helmet"}));
    CHECK(hidden_pack.has_value());
    if (!hidden_pack) return;
    const FtxSurface native = *ReadFtxSurface(native_pack, 0), with_copies = *ReadFtxSurface(copied_pack, 0),
                     hidden = *ReadFtxSurface(*hidden_pack, 0);
    std::vector<FtxSurface> weapons;
    for (const WeaponTexture& weapon : WeaponTexturesOf(klass)) weapons.push_back(*ReadFtxSurface(cpk.Read(*cpk.Find(WeaponAtlasName(klass, weapon))), 0));
    std::array<const FtxSurface*, 16> before{}, after{}, bare{};
    before[0] = &native;
    after[0] = &with_copies;
    bare[0] = &hidden;
    for (size_t w = 0; w < weapons.size(); ++w) before[WeaponTexturesOf(klass)[w].texture] = after[WeaponTexturesOf(klass)[w].texture] =
        bare[WeaponTexturesOf(klass)[w].texture] = &weapons[w];
    long rendered = 0, native_off = 0, helmet_pixels = 0, beside = 0, headless = 0;
    for (const std::string& name : animations) {
        size_t a = 0;
        while (a < original->animations.size() && original->animations[a].name != name) ++a;
        CHECK(a < original->animations.size());
        if (a >= original->animations.size()) continue;
        for (const auto& frames : AnimationTicks(*original, a)) {
            ++rendered;
            const SpriteImage o = RenderTick(*original, a, frames, before, 0.5f);
            const SpriteImage c = RenderTick(*patched, a, frames, after, 0.5f);
            const SpriteImage h = RenderTick(*patched, a, frames, bare, 0.5f);
            int worst = 0;
            for (size_t p = 0; p < o.rgba.size(); ++p) worst = std::max(worst, std::abs(int(o.rgba[p]) - int(c.rgba[p])));
            native_off += worst > 1; // the same texels at other coordinates: float rounding moves a channel by one at most
            size_t helmet = 0, head = 0, game_head = 0, native_head = 0;
            for (size_t p = 0; p < h.layer.size(); ++p) {
                if (o.layer[p] != kNoLayer && o.rgba[p * 4 + 3] >= 32) {
                    const uint32_t layer = o.layer[p], id = original->layers[layer].id;
                    native_head += id >= 1100 && id < 1200 && !off_head.count(layer) && kind[id] == HelmetSprite::kBareHead;
                }
                if (h.layer[p] == kNoLayer || h.rgba[p * 4 + 3] < 32) continue;
                const uint32_t layer = h.layer[p], id = patched->layers[layer].id;
                game_head += id >= 1200 && id < 1300;
                if (id < 1100 || id >= 1200) continue;
                if (off_head.count(layer) || kind[id] != HelmetSprite::kBareHead) ++helmet;
                else ++head;
            }
            helmet_pixels += long(helmet);
            beside += head && game_head;
            headless += native_head > 20 && !head;
        }
    }
    std::printf("Fighter helmet contexts rendered: %zu animations, %ld ticks; native drawn otherwise %ld, helmet pixels %ld, head beside the "
                "game's head %ld, helmet on the head left without a head %ld\n",
                animations.size(), rendered, native_off, helmet_pixels, beside, headless);
    CHECK(animations.size() == 93 && native_off == 0 && helmet_pixels == 0 && beside == 0 && headless == 0);
}

// With a Fighter's helmet hidden the overlay serves the model with the helmet copies and every native Fighter atlas with
// them; a Fighter that keeps its helmet gets them in its own atlas, the hidden one does not.
void TestRealHelmetHiddenOverlay(const fs::path& base, const fs::path& source_dir) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    const fs::path archive_path = app0 / "DRACRO.CPK";
    std::error_code ec;
    if (!fs::is_regular_file(archive_path, ec)) return;
    const fs::path user = base / "helmet_overlay_user";
    fs::remove_all(user);
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{0, 2}, {0, 2}, {1, 3}}));
    CustomStore store(CustomStorePath(user));
    CustomLook hidden = Hidden(2, {"helmet"});
    hidden.identity = IdentityFor(0, 0x1d);
    CustomLook painted = Painted(2, {"helmet"}, {200, 40, 40});
    painted.identity = IdentityFor(0, 0x1e);
    CustomLook hair = HairLook({30, 90, 230});
    hair.identity = IdentityFor(0, 0x1f);
    store.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kFighter}, hidden);
    store.Set({"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kFighter}, painted);
    store.Set({"CUSA10454", "SAVEDATA00", 0, 2, CharacterClass::kAmazon}, hair);
    std::vector<std::string> notes;
    const std::vector<CustomInstance> planned = PlanCustomInstances(store, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes);
    CHECK(planned.size() == 3);
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = PrimedRegions(base / "region_cache", {CharacterClass::kFighter, CharacterClass::kAmazon});
    CharacterArt art(sources);
    const std::optional<CustomOverlay> built = BuildCustomOverlay(archive_path, planned, art, notes);
    CHECK(built && built->runtime.size() == 3);
    if (!built || built->runtime.size() != 3) return;
    CpkArchive original, served;
    CHECK(original.Open(archive_path) && OpenOverlaid(archive_path, built->overlay, served));
    CHECK(served.entries().size() == original.entries().size() + 3);
    const auto read_served = [&](const std::string& path) {
        const CpkEntry* entry = served.Find(path);
        return entry ? ReadOverlaid(archive_path, built->overlay, entry->offset, entry->size) : std::vector<uint8_t>{};
    };
    const std::vector<uint8_t> model = original.Read(*original.Find(GameModelName(CharacterClass::kFighter)));
    CHECK(read_served(GameModelName(CharacterClass::kFighter)) == FighterModelWithHelmetCopies(model));
    for (int color = 0; color < kNativeColorCount; ++color) {
        std::vector<uint8_t> expected = original.Read(*original.Find(AtlasName(CharacterClass::kFighter, color)));
        CHECK(AddHelmetCopies(expected) && read_served(AtlasName(CharacterClass::kFighter, color)) == expected);
    }
    size_t moved = 0;
    for (const CpkEntry& entry : original.entries()) {
        const CpkEntry* kept = served.Find(entry.path);
        const bool replaced = entry.path.rfind("player/Fighter0", 0) == 0 && (entry.path.find(".ftx") == 16 || entry.path == "player/Fighter00.mbs");
        moved += !kept || (!replaced && (kept->offset != entry.offset || kept->size != entry.size));
    }
    CHECK(moved == 0);
    const std::vector<RegionMap>* maps = art.Regions(CharacterClass::kFighter);
    const std::vector<uint8_t> source = original.Read(*original.Find(NativeColorAtlas(CharacterClass::kFighter, 2)));
    for (size_t i = 0; i < 2; ++i) {
        std::optional<std::vector<uint8_t>> expected = CustomizeAtlas(source, *maps, CharacterClass::kFighter, planned[i].look);
        CHECK(expected.has_value());
        if (!expected) continue;
        const PartLook* helmet = planned[i].look.Find("helmet");
        if (!(helmet && helmet->hidden)) CHECK(AddHelmetCopies(*expected));
        CHECK(read_served(planned[i].entry) == *expected);
    }
}

// Online: another player's look arrives as a recipe and is built, from this client's own files, into a texture reserved
// at launch; byte for byte what the saved-look pipeline serves for the same look, weapons included.
void TestRemoteLookParity(const fs::path& base, const fs::path& source_dir) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    const fs::path archive_path = app0 / "DRACRO.CPK";
    std::error_code ec;
    if (!fs::is_regular_file(archive_path, ec)) {
        std::printf("installed game not present, skipping the remote look parity check\n");
        return;
    }
    CpkArchive original;
    CHECK(original.Open(archive_path));
    std::string error;
    const std::optional<std::vector<RemoteTextureSet>> plan = PlanRemoteTextures(original, &error);
    CHECK(plan && plan->size() == size_t(6 * kNativeColorCount * kRemoteLooksPerPreset));
    if (!plan) return;
    uint64_t total = 0;
    for (const RemoteTextureSet& set : *plan) {
        const CpkEntry* atlas = original.Find(NativeColorAtlas(set.klass, set.base));
        CHECK(atlas && std::max(atlas->size, atlas->extract_size) == set.atlas.size);
        CHECK(set.weapons.size() == WeaponPacksOf(set.klass).size());
        for (const RemoteEntry& weapon : set.weapons) CHECK(weapon.size > 0);
        total += set.atlas.size;
        for (const RemoteEntry& weapon : set.weapons) total += weapon.size;
        if (set.index == 0)
            std::printf("remote textures: %s colour %d atlas %llu bytes\n", std::string(ClassName(set.klass)).c_str(), set.base,
                        static_cast<unsigned long long>(set.atlas.size));
    }
    std::printf("remote textures: %zu sets, %llu MB of archive space reserved (no memory until a look is built), archive has %zu entries\n",
                plan->size(), static_cast<unsigned long long>(total >> 20), original.entries().size());

    const fs::path user = base / "remote_parity_user";
    fs::remove_all(user);
    WriteSaveFor(user, "CUSA10454", "SAVEDATA00", SaveWithCharacters({{0, 0}, {2, 1}, {0, 0}}));
    CustomLook fighter{true, 0, {}};
    fighter.identity = IdentityFor(0, 0x1d);
    fighter.SetPartColor("armor", Rgb{0x22, 0xaa, 0x55});
    fighter.SetPartHidden("helmet", true);
    fighter.SetPartColor("horns", Rgb{0x22, 0x55, 0xff});
    fighter.SetPartColor("shield_accent", Rgb{0xdd, 0x22, 0x22});
    CustomLook elf{true, 1, {}};
    elf.identity = IdentityFor(0, 0x1e);
    elf.SetPartHidden("hood", true);
    elf.SetPartColor("bow", Rgb{0x10, 0xc0, 0x40});
    CustomLook red_fighter{true, 0, {}};
    red_fighter.identity = IdentityFor(0, 0x1f);
    red_fighter.SetPartColor("armor", Rgb{0xcc, 0x10, 0x10});
    red_fighter.SetPartColor("sword", Rgb{0xff, 0xd0, 0x00});
    CustomStore store(CustomStorePath(user));
    store.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kFighter}, fighter);
    store.Set({"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kElf}, elf);
    store.Set({"CUSA10454", "SAVEDATA00", 0, 2, CharacterClass::kFighter}, red_fighter);
    std::vector<std::string> notes;
    const std::vector<CustomInstance> planned = PlanCustomInstances(store, DiscoverSaves(user, "CUSA10454"), "CUSA10454", notes);
    CHECK(planned.size() == 3);
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = PrimedRegions(base / "region_cache", {CharacterClass::kFighter, CharacterClass::kElf});
    CharacterArt art(sources);
    const std::optional<CustomOverlay> built = BuildCustomOverlay(archive_path, planned, art, notes, &*plan);
    CHECK(built && built->runtime.size() == 3 && built->remote.size() == plan->size() && built->helmet_copies);
    if (!built || built->runtime.size() != 3 || built->remote.size() != plan->size()) return;

    // The reserved textures are listed where the overlay leaves room for them; nothing old moved.
    CpkArchive served;
    CHECK(OpenOverlaid(archive_path, built->overlay, served));
    size_t reserved = 0;
    for (const RemoteTextureSet& set : built->remote) {
        for (const RemoteEntry* entry : {&set.atlas}) {
            const CpkEntry* listed = served.Find(entry->name);
            CHECK(listed && listed->offset == entry->offset && listed->size == entry->size && listed->extract_size == entry->size);
            ++reserved;
        }
        for (const RemoteEntry& weapon : set.weapons) {
            const CpkEntry* listed = served.Find(weapon.name);
            CHECK(listed && listed->offset == weapon.offset && listed->size == weapon.size);
            ++reserved;
        }
    }
    CHECK(built->overlay.reserved.size() == reserved);
    // Three atlases, the bow, and the shield and the sword both held and thrown.
    CHECK(served.entries().size() == original.entries().size() + 3 + 5 + reserved);
    const auto read_served = [&](const std::string& path) {
        const CpkEntry* entry = served.Find(path);
        return entry ? ReadOverlaid(archive_path, built->overlay, entry->offset, entry->size) : std::vector<uint8_t>{};
    };

    // Each saved look carries its recipe for the room.
    for (size_t i = 0; i < planned.size(); ++i) {
        const std::optional<appearance_net::Recipe> recipe = RecipeOfLook(planned[i].instance.klass, planned[i].instance.base, planned[i].look);
        const AppearanceInstance& runtime = built->runtime[i];
        CHECK(recipe && std::vector<uint8_t>(runtime.recipe, runtime.recipe + runtime.recipe_size) == appearance_net::Encode(*recipe));
    }

    // Player B's client: the recipes arrive and are built from its own files.
    std::map<std::string, std::vector<uint8_t>> remote_bytes;
    RemoteLooks::Host host;
    host.threaded = false;
    host.now_ms = [] { return uint64_t(1000000); };
    host.log = [&](const std::string& line) { notes.push_back(line); };
    host.serve = [&](const RemoteEntry& entry, const uint8_t* data) {
        const CpkEntry* listed = served.Find(entry.name);
        CHECK(listed && listed->offset == entry.offset && listed->size == entry.size);
        remote_bytes[entry.name] = std::vector<uint8_t>(data, data + entry.size);
        return true;
    };
    host.build = [&](CharacterClass klass, int color, const CustomLook& look, std::string* why) -> std::optional<LookTextures> {
        const EntryReader read = [&](const std::string& entry) {
            const CpkEntry* found = original.Find(entry);
            return found ? original.Read(*found) : std::vector<uint8_t>{};
        };
        const std::vector<RegionMap>* maps = art.Regions(klass);
        if (!maps) return std::nullopt;
        std::vector<std::string> weapon_notes;
        return BuildLookTextures(read(NativeColorAtlas(klass, color)), read, *maps, klass, look, built->helmet_copies, weapon_notes, why);
    };
    RemoteLooks looks(built->remote, host);
    for (int slot = 1; slot <= 3; ++slot) {
        const AppearanceInstance& from = built->runtime[size_t(slot - 1)];
        looks.Set(slot, std::span<const uint8_t>(from.recipe, from.recipe_size));
    }
    looks.Drain();
    const AppearanceInstance* a = looks.Of(1, 0, 0);
    const AppearanceInstance* e = looks.Of(2, 2, 1);
    const AppearanceInstance* r = looks.Of(3, 0, 0);
    CHECK(a && e && r && a != r);
    if (!a || !e || !r) return;
    CHECK(std::string(a->entry) == "PLAYER/FIGHTER00_NET1.FTX" && std::string(r->entry) == "PLAYER/FIGHTER00_NET2.FTX" &&
          std::string(e->entry) == "PLAYER/ELF01_NET1.FTX");
    // Same bytes as the saved-look pipeline, per atlas and per default weapon.
    CHECK(!remote_bytes[a->entry].empty() && remote_bytes[a->entry] == read_served(built->runtime[0].entry));
    CHECK(!remote_bytes[e->entry].empty() && remote_bytes[e->entry] == read_served(built->runtime[1].entry));
    CHECK(!remote_bytes[r->entry].empty() && remote_bytes[r->entry] == read_served(built->runtime[2].entry));
    CHECK(remote_bytes[a->entry] != remote_bytes[r->entry]); // two Fighters, two atlases
    CHECK(std::string(a->weapons[1].entry) == "PLAYER/FIGHTER00_SHIELD01_NET1.FTX" && a->weapons[0].entry[0] == 0);
    CHECK(remote_bytes[a->weapons[1].entry] == read_served(built->runtime[0].weapons[1].entry));
    CHECK(std::string(r->weapons[0].entry) == "PLAYER/FIGHTER00_ARMS01_NET2.FTX" && r->weapons[1].entry[0] == 0);
    CHECK(remote_bytes[r->weapons[0].entry] == read_served(built->runtime[2].weapons[0].entry));
    CHECK(std::string(a->lost[1].entry) == "PLAYER/FIGHTER00_SHIELD01_LOST_NET1.FTX" && a->lost[0].entry[0] == 0);
    CHECK(std::string(a->lost[1].native) == "PLAYER/FIGHTER00_SHIELD01_LOST.FTX" && e->lost[0].entry[0] == 0);
    CHECK(!remote_bytes[a->lost[1].entry].empty() && remote_bytes[a->lost[1].entry] == read_served(built->runtime[0].lost[1].entry));
    CHECK(std::string(r->lost[0].entry) == "PLAYER/FIGHTER00_ARMS01_LOST_NET2.FTX" && r->lost[1].entry[0] == 0);
    CHECK(!remote_bytes[r->lost[0].entry].empty() && remote_bytes[r->lost[0].entry] == read_served(built->runtime[2].lost[0].entry));
    CHECK(std::string(e->weapons[0].entry) == "PLAYER/ELF01_ARMS01_NET1.FTX");
    CHECK(remote_bytes[e->weapons[0].entry] == read_served(built->runtime[1].weapons[0].entry));
    // The hidden helmet's atlas leaves the copies empty; the other Fighter's atlas has them, as served natives do.
    std::vector<uint8_t> native = original.Read(*original.Find(NativeColorAtlas(CharacterClass::kFighter, 0)));
    CHECK(AddHelmetCopies(native) && read_served(NativeColorAtlas(CharacterClass::kFighter, 0)) == native);
    std::printf("remote look parity: %zu reserved textures, Fighter/Elf/Fighter recipes of %u/%u/%u bytes built identical to saved looks\n",
                reserved, unsigned(built->runtime[0].recipe_size), unsigned(built->runtime[1].recipe_size),
                unsigned(built->runtime[2].recipe_size));
}

void TestFighterParts(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kFighter;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const PartRender r{art, klass, *select};
    const auto part = [&](const char* key) { return FindCustomPart(klass, key); };
    const CustomPart* armor = part("armor");
    const CustomPart* trim = part("trim");
    const CustomPart* leather = part("leather");
    const CustomPart* eye = part("eye");
    const CustomPart* crest = part("crest");
    const CustomPart* gem = part("crest_accent");
    const CustomPart* horns = part("horns");
    const CustomPart* helmet = part("helmet");
    const CustomPart* face = part("face");
    const CustomPart* sword = part("sword");
    const CustomPart* shield = part("shield");
    const CustomPart* band = part("shield_accent");
    CHECK(armor && trim && leather && eye && crest && gem && horns && helmet && face && sword && shield && band);
    if (!armor || !trim || !leather || !eye || !crest || !gem || !horns || !helmet || !face || !sword || !shield || !band) return;
    std::vector<std::string> keys;
    for (const CustomPart& each : CustomPartsOf(klass)) keys.emplace_back(each.key);
    CHECK((keys == std::vector<std::string>{"armor", "trim", "leather", "eye", "crest", "crest_accent", "horns", "helmet", "face", "sword",
                                            "shield", "shield_accent"}));
    CHECK(PartLabel(klass, "eye") == "Eye" && PartLabel(klass, "crest_accent") == "Crest Accent" && PartLabel(klass, "horns") == "Horns" &&
          PartLabel(klass, "helmet") == "Helmet" && PartLabel(klass, "crest") == "Crest" && PartLabel(klass, "leather") == "Leather");
    CHECK(FindCustomPart(klass, "accent") == nullptr); // the visor glow was never an accent of the armor
    const std::span<const WeaponTexture> weapons = WeaponTexturesOf(klass);
    CHECK(weapons.size() == 2 && weapons[0].name == "ARMS01" && weapons[0].texture == 1 && weapons[1].name == "SHIELD01" &&
          weapons[1].texture == 2);
    CHECK(sword->weapon == 0 && shield->weapon == 1 && WeaponPartOfTexture(klass, 1) == sword && WeaponPartOfTexture(klass, 2) == shield);
    CHECK(band->weapon == 1 && band->accent && WeaponPartOf(klass, 1) == shield &&
          WeaponAccentOf(klass, 1) == band && WeaponAccentOf(klass, 0) == nullptr);
    CHECK(band->label == "Shield Accent" && trim->label == "Engraved Trim");
    // The engraved pauldrons are whole pieces, not a colour region of them; the visor glow is a material of its own.
    CHECK(trim->mark == PaintedMark::kNone && trim->piece_regions == 0 && trim->OwnsPiece(800) && trim->OwnsPiece(807) && trim->OwnsPiece(899));
    CHECK(eye->mark == PaintedMark::kSkinTone && eye->tone.size() == size_t(kNativeColorCount) && eye->regions == 0);
    CHECK(gem->OwnsPiece(900) && crest->OwnsPiece(900) && gem->mark == PaintedMark::kPainted && gem->piece_regions != 0);
    CHECK(helmet->OwnsPiece(1100) && horns->OwnsPiece(1100) && horns->mark == PaintedMark::kHorn && helmet->mark == PaintedMark::kNone);
    CHECK(!face->OwnsPiece(1100) && face->OwnsPiece(1200));

    // The visor glow is its own material: blue, yellow, blue, teal, pale blue through the presets. The crest's gem shifts
    // otherwise and stays the crest's; the shield's band is a texture of its own.
    const std::vector<RegionMap>& maps = *art.Regions(klass);
    const uint16_t eye_bit = PieceBitOf(klass, *eye);
    size_t glow = 0;
    for (const uint16_t v : maps.front().pieces) glow += (v & eye_bit) != 0;
    CHECK(glow > 100 && glow < 5000);

    const auto body_parts = {armor, trim, leather, eye, crest, gem, horns, helmet};
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        size_t sword_pixels = 0, shield_pixels = 0, band_pixels = 0, crest_pixels = 0, gem_pixels = 0, eye_pixels = 0, horn_pixels = 0, helmet_pixels = 0,
               trim_pixels = 0, trim_expected = 0, wrong = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (!r.Visible(native, p)) continue;
            const CustomPart* owner = r.PartOf(native, p);
            const uint32_t id = r.IdAt(native, p);
            if (native.texture[p] == 1) {
                sword_pixels += owner == sword;
                wrong += owner != sword;
            } else if (native.texture[p] == 2) {
                shield_pixels += owner == shield;
                band_pixels += owner == band;
                wrong += owner != shield && owner != band;
            } else {
                const bool in_crest = id >= 900 && id <= 914, in_helmet = id >= 1100 && id <= 1135, in_trim = id >= 800 && id <= 899;
                wrong += owner == sword || owner == shield || owner == band || in_crest != (owner == crest || owner == gem);
                // The helmet sprite holds helmet, horns and eye and nothing else; Leather never reaches the head or the crest.
                wrong += in_helmet && owner != helmet && owner != horns && owner != eye && owner != face;
                wrong += (in_helmet || in_crest || in_trim) && (owner == leather || owner == armor);
                crest_pixels += owner == crest;
                gem_pixels += owner == gem;
                eye_pixels += owner == eye;
                horn_pixels += owner == horns;
                helmet_pixels += owner == helmet;
                trim_expected += in_trim;
                trim_pixels += in_trim && owner == trim;
            }
        }
        CHECK(sword_pixels > 2000 && shield_pixels > 6000 && band_pixels > 1000 && crest_pixels > 400 && gem_pixels > 400 && wrong == 0);
        CHECK(horn_pixels > 600 && helmet_pixels > 600 && eye_pixels > 0);
        CHECK(trim_expected > 2000 && trim_pixels == trim_expected); // the engraved pauldrons are complete, every pixel of them

        // Each colour reaches its own part and no other; hiding a part removes nothing of the others.
        for (const CustomPart* painted : body_parts) {
            const std::string key(painted->key);
            const SpriteImage after = *art.CustomPreview(klass, color, Painted(color, {key.c_str()}, {0, 255, 64}));
            const PartEffect own = EffectOn(r, native, after, painted);
            CHECK(own.pixels > 0 && own.removed == 0 && (own.pixels < 50 || own.moved * 100 >= own.pixels * 80));
            const SpriteImage without = *art.CustomPreview(klass, color, Hidden(color, {key.c_str()}));
            const PartEffect gone = EffectOn(r, native, without, painted);
            // Helmet and horns hidden over the dark knight behind them move little; TestFighterHelmetAndHorns checks that none is left.
            CHECK(painted == horns || painted == helmet || gone.pixels < 50 || gone.moved * 100 >= gone.pixels * (painted == gem ? 50 : 60)); // its texels cleared: what lies behind shows (a gem over its own frame barely shows it)
            // A neighbour drawn translucent over the part, or filtered with it along their edge, blends with it: a
            // neighbour pixel counts only away from the part's rim and where hiding the part leaves it unchanged.
            std::vector<uint8_t> rim(native.layer.size(), 0);
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (!r.Visible(native, p) || r.PartOf(native, p) != painted) continue;
                const int x = int(p % size_t(native.width)), y = int(p / size_t(native.width));
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (x + dx >= 0 && y + dy >= 0 && x + dx < native.width && y + dy < native.height) {
                            rim[size_t(y + dy) * size_t(native.width) + size_t(x + dx)] = 1;
                        }
                    }
                }
            }
            for (const CustomPart& other : CustomPartsOf(klass)) {
                if (&other == painted) continue;
                size_t pixels = 0, leaked = 0, removed = 0;
                for (size_t p = 0; p < native.layer.size(); ++p) {
                    if (!r.Visible(native, p) || r.PartOf(native, p) != &other) continue;
                    ++pixels;
                    leaked += !rim[p] && PartRender::Delta(native, after, p) > 24 && PartRender::Delta(native, without, p) <= 2;
                    removed += !rim[p] && int(without.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]);
                }
                CHECK(leaked * 100 <= pixels && removed * 100 <= pixels * 2 + 2);
            }
        }
        // Hidden armour leaves what the game draws without it, and nothing in its place.
        const SpriteImage unarmoured = *art.CustomPreview(klass, color, Hidden(color, {"armor"}));
        const PartEffect plate = EffectOn(r, native, unarmoured, armor);
        CHECK(plate.removed * 100 >= plate.pixels * 80 && Damage(r, native, unarmoured, [](uint32_t, size_t) { return true; }).created == 0);

        // The weapons and the shield's band: each takes its colour and its visibility alone.
        const SpriteImage red_sword = *art.CustomPreview(klass, color, Painted(color, {"sword"}, {220, 40, 40}));
        CHECK(EffectOn(r, native, red_sword, sword).moved * 100 >= EffectOn(r, native, red_sword, sword).pixels * 90);
        CHECK(EffectOnTexture(native, red_sword, 2).moved == 0 && EffectOnTexture(native, red_sword, 0).moved * 100 <= EffectOnTexture(native, red_sword, 0).pixels);
        const SpriteImage green_shield = *art.CustomPreview(klass, color, Painted(color, {"shield"}, {40, 200, 60}));
        CHECK(EffectOn(r, native, green_shield, shield).moved * 100 >= EffectOn(r, native, green_shield, shield).pixels * 80);
        CHECK(EffectOn(r, native, green_shield, band).moved * 100 <= EffectOn(r, native, green_shield, band).pixels * 10); // only its soft rim
        CHECK(EffectOnTexture(native, green_shield, 1).moved == 0);
        const SpriteImage red_band = *art.CustomPreview(klass, color, Painted(color, {"shield_accent"}, {230, 30, 30}));
        CHECK(EffectOn(r, native, red_band, band).moved * 100 >= EffectOn(r, native, red_band, band).pixels * 80);
        CHECK(EffectOn(r, native, red_band, shield).moved * 100 <= EffectOn(r, native, red_band, shield).pixels * 3);
        const SpriteImage no_band = *art.CustomPreview(klass, color, Hidden(color, {"shield_accent"}));
        CHECK(EffectOn(r, native, no_band, band).moved * 100 >= EffectOn(r, native, no_band, band).pixels * 90);
        CHECK(EffectOn(r, native, no_band, shield).moved * 100 <= EffectOn(r, native, no_band, shield).pixels * 3);
        const SpriteImage no_sword = *art.CustomPreview(klass, color, Hidden(color, {"sword"}));
        CHECK(EffectOnTexture(native, no_sword, 1).pixels > 0 && DrawnFrom(no_sword, 1) == 0);
        CHECK(EffectOnTexture(native, no_sword, 2).moved * 100 <= EffectOnTexture(native, no_sword, 2).pixels);
        CHECK(EffectOnTexture(native, no_sword, 0).removed * 100 <= EffectOnTexture(native, no_sword, 0).pixels);
        // The shield hidden leaves its band, which is a part of its own.
        const SpriteImage no_shield = *art.CustomPreview(klass, color, Hidden(color, {"shield"}));
        CHECK(EffectOn(r, native, no_shield, shield).moved * 100 >= EffectOn(r, native, no_shield, shield).pixels * 75);
        CHECK(EffectOn(r, native, no_shield, band).removed * 100 <= EffectOn(r, native, no_shield, band).pixels * 30); // its soft rim
        CHECK(EffectOnTexture(native, no_shield, 1).moved * 100 <= EffectOnTexture(native, no_shield, 1).pixels);
        const SpriteImage no_crest = *art.CustomPreview(klass, color, Hidden(color, {"crest"}));
        size_t crest_left = 0;
        for (size_t p = 0; p < no_crest.layer.size(); ++p) {
            crest_left += no_crest.layer[p] != kNoLayer && no_crest.rgba[p * 4 + 3] >= 64 && r.IdAt(no_crest, p) == 900 && r.PartOf(native, p) == crest;
        }
        CHECK(crest_left <= 12 && Damage(r, native, no_crest, [](uint32_t, size_t) { return true; }).created == 0);

        // Crest and its gem hide on their own too.
        const SpriteImage no_gem = *art.CustomPreview(klass, color, Hidden(color, {"crest_accent"}));
        const SpriteImage no_frame = *art.CustomPreview(klass, color, Hidden(color, {"crest"}));
        CHECK(EffectOn(r, native, no_gem, gem).moved * 100 >= EffectOn(r, native, no_gem, gem).pixels * 50);
        CHECK(EffectOn(r, native, no_gem, crest).moved * 100 <= EffectOn(r, native, no_gem, crest).pixels * 3);
        CHECK(EffectOn(r, native, no_frame, gem).moved * 100 <= EffectOn(r, native, no_frame, gem).pixels * 6);
    }

    // On the atlas, texel by texel: a part's colour, its hiding and a random colour change only the part's own texels.
    std::mt19937 random(7);
    for (int color : {0, 3}) {
        const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, color);
        for (const CustomPart* each : body_parts) {
            const std::string key(each->key);
            for (const CustomLook& look : {Painted(color, {key.c_str()}, {200, 40, 160}), Hidden(color, {key.c_str()})}) {
                if (each == helmet && look.parts.front().hidden) continue; // the bare head: TestFighterBareHead
                const AtlasChange change = ChangeOnAtlas(klass, maps, atlas, look, {each});
                CHECK(change.inside > 0 && change.inside_changed * 100 >= change.inside * 60 && change.outside_changed == 0);
            }
            CustomLook randomized{true, uint8_t(color), {}};
            randomized.SetPartColor(key, NextRandomColor(random, std::nullopt));
            CHECK(ChangeOnAtlas(klass, maps, atlas, randomized, {each}).outside_changed == 0);
        }
        // Armour recolour leaves the glow, the trim and the crest; the glow's colour leaves the armour.
        const AtlasChange gold = ChangeOnAtlas(klass, maps, atlas, Painted(color, {"armor"}, {200, 150, 40}), {armor});
        CHECK(gold.outside_changed == 0);
        // Hidden armour and leather together leave nothing of either.
        const AtlasChange bare = ChangeOnAtlas(klass, maps, atlas, Hidden(color, {"armor", "leather"}), {armor, leather});
        CHECK(bare.inside > 0 && bare.inside_cleared == bare.inside && bare.outside_changed == 0);
    }

    // All Colors Random: every part a colour, the base and the visibility kept.
    CustomLook all{true, 2, {}};
    all.SetPartHidden("armor", true);
    all.SetPartHidden("shield_accent", true);
    all.RandomizeColors(klass, random);
    CHECK(all.base == 2 && all.Find("armor")->hidden && all.Find("shield_accent")->hidden);
    for (const CustomPart& each : CustomPartsOf(klass)) CHECK(all.Find(each.key) && all.Find(each.key)->color);

    // In game: the served atlas matches the preview, and gameplay poses lose the armour and gain nothing.
    CustomLook mixed = Hidden(0, {"armor", "trim", "shield_accent"});
    mixed.SetPartColor("eye", {230, 30, 30});
    mixed.SetPartHidden("horns", true);
    mixed.SetPartColor("crest_accent", {30, 90, 220});
    mixed.SetPartColor("crest", {30, 200, 90});
    CheckServedLook(art, cpk, klass, *select, mixed);
    const std::optional<Mbs> game = ParseMbs(cpk.Read(*cpk.Find(GameModelName(klass))));
    CHECK(game.has_value());
    if (!game) return;
    for (const auto& [animation, frame] : {std::pair{"IDLE", 0}, std::pair{"MOVE_2", 4}, std::pair{"RUN_ATTACK", 3}}) {
        const SpriteImage native = RenderGamePose(cpk, maps, klass, *game, animation, size_t(frame), CustomLook{true, 0, {}});
        const SpriteImage hidden = RenderGamePose(cpk, maps, klass, *game, animation, size_t(frame), Hidden(0, {"armor"}));
        size_t body = 0, removed = 0, created = 0;
        for (size_t p = 0; p < native.layer.size() && p < hidden.layer.size(); ++p) {
            created += hidden.rgba[p * 4 + 3] > native.rgba[p * 4 + 3] + 8;
            if (native.layer[p] == kNoLayer || native.texture[p] != 0 || native.rgba[p * 4 + 3] < 128) continue;
            ++body;
            removed += int(hidden.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]);
        }
        CHECK(body > 1000 && removed * 100 >= body * 40 && created == 0);
    }

    // Runtime weapons: re-encoded with the preview's shader; untouched blocks stay byte-identical.
    for (size_t w = 0; w < weapons.size(); ++w) {
        const CustomPart* weapon = WeaponPartOf(klass, w);
        const std::vector<uint8_t> pack = cpk.Read(*cpk.Find(WeaponAtlasName(klass, weapons[w])));
        CHECK(CustomizeWeapon(pack, klass, w, CustomLook{true, 0, {}}) == pack);
        CHECK(CustomizeWeapon(pack, klass, w, Painted(0, {w == 0 ? "shield" : "sword"})) == pack); // the other weapon's look
        CHECK((CustomizeWeapon(pack, klass, w, Painted(0, {"shield_accent"})) == pack) == (w == 0));
        for (const CustomLook& look : {Painted(0, {std::string(weapon->key).c_str()}, {200, 40, 40}), Hidden(0, {"shield_accent"})}) {
            const std::optional<std::vector<uint8_t>> custom = CustomizeWeapon(pack, klass, w, look);
            CHECK(custom.has_value() && (*custom != pack) == WeaponChanged(klass, w, look));
            if (!custom || *custom == pack) continue;
            const std::optional<FtxSurfaceLayout> layout = FtxLayoutOf(pack, 0);
            const std::optional<FtxSurface> original = ReadFtxSurface(pack, 0);
            const std::optional<FtxSurface> served = ReadFtxSurface(*custom, 0);
            CHECK(layout && original && served);
            if (!layout || !original || !served) continue;
            const WeaponShader shader(klass, look, w, [&](int x, int y) { return original->Texel(x, y); }, original->width(), original->height());
            double error = 0.0;
            size_t samples = 0, outside = 0;
            for (int by = 0; by < layout->height / 4; by += 3) {
                for (int bx = 0; bx < layout->width / 4; bx += 3) {
                    bool opaque = false;
                    for (int t = 0; t < 16; ++t) opaque |= original->Texel(bx * 4 + (t & 3), by * 4 + (t >> 2))[3] != 0;
                    const size_t at = FtxBlockOffset(*layout, bx, by);
                    if (!opaque) {
                        outside += std::memcmp(pack.data() + at, custom->data() + at, 16) != 0;
                        continue;
                    }
                    for (int t = 0; t < 16; ++t) {
                        std::array<uint8_t, 4> expected = original->Texel(bx * 4 + (t & 3), by * 4 + (t >> 2));
                        shader.Apply(expected);
                        const std::array<uint8_t, 4> got = served->Texel(bx * 4 + (t & 3), by * 4 + (t >> 2));
                        for (int c = 0; c < 4; ++c) error += std::abs(int(got[c]) - int(expected[c]));
                        samples += 4;
                    }
                }
            }
            CHECK(outside == 0 && samples > 0 && error / double(samples) < 4.0);
        }
    }
    // The band is the shield's strongly blue paint; its soft edge blends the two parts.
    CHECK(AccentWeight({40, 90, 230, 255}) == 1.0f && AccentWeight({120, 118, 100, 255}) == 0.0f && AccentWeight({40, 90, 230, 0}) == 0.0f);
    const float edge = AccentWeight({100, 110, 150, 255});
    CHECK(edge > 0.0f && edge < 1.0f);
}

void TestDwarfParts(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kDwarf;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const PartRender r{art, klass, *select};
    std::vector<std::string> keys;
    for (const CustomPart& part : CustomPartsOf(klass)) keys.emplace_back(part.key);
    CHECK((keys == std::vector<std::string>{"beard", "cape", "skin", "helmet", "eye", "feather", "wrist_guards", "belt", "boots", "hammers"}));
    const auto part = [&](const char* key) { return FindCustomPart(klass, key); };
    CHECK(part("beard")->label == "Beard" && part("cape")->label == "Cape" && part("feather")->label == "Feather");
    // The helmet and its feathers are parts of their own, hidden like any other.
    CHECK(part("helmet") && part("feather") && part("helmet")->bare_underlay == "skin" && part("feather")->bare_underlay.empty());
    // Piece sets are disjoint but for the eye, painted on the helmet's own pieces and told apart by being alike in every
    // preset while the helmet is recoloured.
    CHECK(part("eye")->label == "Eye" && part("eye")->mark == PaintedMark::kSteady);
    for (uint32_t id = 0; id < 1000; ++id) {
        size_t owners = 0;
        for (const CustomPart& candidate : CustomPartsOf(klass)) owners += candidate.OwnsPiece(id) && &candidate != part("eye");
        CHECK(owners <= 1 && (!part("eye")->OwnsPiece(id) || part("helmet")->OwnsPiece(id)));
    }

    // Representative select pieces resolve to their semantic part where the figure is clicked.
    const SpriteImage native0 = *art.Preview(klass, 0);
    const auto share = [&](std::initializer_list<uint32_t> ids, const CustomPart* expected) {
        size_t pixels = 0, hits = 0;
        for (size_t p = 0; p < native0.layer.size(); ++p) {
            if (!r.Visible(native0, p) || std::find(ids.begin(), ids.end(), r.IdAt(native0, p)) == ids.end()) continue;
            ++pixels;
            hits += r.PartOf(native0, p) == expected;
        }
        return std::pair{pixels, hits};
    };
    const auto all_of = [&](std::initializer_list<uint32_t> ids, const char* key, size_t percent) {
        const auto [pixels, hits] = share(ids, part(key));
        CHECK(pixels > 200 && hits * 100 >= pixels * percent);
    };
    all_of({0}, "beard", 99);
    all_of({1, 3}, "feather", 99);
    all_of({800, 810}, "cape", 99);
    all_of({120, 122, 123, 124}, "belt", 99);
    all_of({135, 141}, "boots", 80);
    all_of({1000, 1005}, "hammers", 99);
    CHECK(share({2}, part("helmet")).second > 300 && share({2}, part("skin")).second > 50); // helmet and face, one piece
    CHECK(share({106, 161}, part("wrist_guards")).second > 1000);

    const std::vector<RegionMap>& maps = *art.Regions(klass);
    const auto unmoved = [](const PartEffect& e) { return e.pixels > 0 && e.moved * 100 <= e.pixels * 5; };
    const auto drawn = [&](const SpriteImage& image, const CustomPart* owner) {
        size_t n = 0;
        for (size_t p = 0; p < image.layer.size(); ++p) n += r.Visible(image, p) && r.PartOf(image, p) == owner;
        return n;
    };
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        // Each colour reaches its own part and no other. Soft fur and fringe drawn over a neighbour blend into its pixels,
        // and a neighbour filters with the part along their edge, so a neighbour pixel counts only away from the part's rim
        // and if hiding the part leaves it unchanged.
        for (const CustomPart& painted : CustomPartsOf(klass)) {
            const std::string key(painted.key);
            const SpriteImage after = *art.CustomPreview(klass, color, Painted(color, {key.c_str()}, {0, 255, 64}));
            const PartEffect own = EffectOn(r, native, after, &painted);
            CHECK(own.pixels > 20 && own.moved * 100 >= own.pixels * 85 && own.removed == 0);
            const SpriteImage without = *art.CustomPreview(klass, color, Hidden(color, {key.c_str()}));
            std::vector<uint8_t> rim(native.layer.size(), 0);
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (!r.Visible(native, p) || r.PartOf(native, p) != &painted) continue;
                const int x = int(p % size_t(native.width)), y = int(p / size_t(native.width));
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (x + dx >= 0 && y + dy >= 0 && x + dx < native.width && y + dy < native.height) {
                            rim[size_t(y + dy) * size_t(native.width) + size_t(x + dx)] = 1;
                        }
                    }
                }
            }
            for (const CustomPart& other : CustomPartsOf(klass)) {
                if (&other == &painted) continue;
                size_t pixels = 0, leaked = 0;
                for (size_t p = 0; p < native.layer.size(); ++p) {
                    if (!r.Visible(native, p) || r.PartOf(native, p) != &other) continue;
                    ++pixels;
                    leaked += !rim[p] && PartRender::Delta(native, after, p) > 24 && PartRender::Delta(native, without, p) <= 2;
                }
                CHECK(pixels > 0 && leaked * 100 <= pixels);
                // Hiding one part removes nothing of another; the skin lies under every translucent fringe, so its own
                // hiding is checked texel by texel on the atlas below.
                const PartEffect kept = EffectOn(r, native, without, &other);
                CHECK(painted.key == "skin" || kept.removed * 100 <= kept.pixels * 2 + 2);
            }
            CHECK(Damage(r, native, without, [](uint32_t, size_t) { return true; }).created == 0);
        }
        // Hiding a part takes its pixels away and paints nothing in their place (the helmet leaves the bare head, checked
        // below).
        for (const char* key : {"beard", "cape", "feather", "hammers", "belt", "wrist_guards", "boots"}) {
            const SpriteImage after = *art.CustomPreview(klass, color, Hidden(color, {key}));
            CHECK(drawn(after, part(key)) * 50 <= drawn(native, part(key)) + 50);
        }
        // The eye is the helmet's opening: helmet and headgear hidden keep it, its colour and its hiding touch it alone.
        const PartEffect eye_native = EffectOn(r, native, native, part("eye"));
        CHECK(eye_native.pixels > 20);
        for (const SpriteImage* gone : {art.CustomPreview(klass, color, Hidden(color, {"helmet"})), art.CustomPreview(klass, color, Hidden(color, {"helmet", "feather"}))}) {
            const PartEffect kept = EffectOn(r, native, *gone, part("eye"));
            CHECK(kept.removed * 10 <= kept.pixels && kept.moved * 10 <= kept.pixels * 2); // only its rim shared with the helmet
        }
        // Hidden, the eye is gone from view: the beard behind the head shows, in some presets close to the eye's grey.
        const SpriteImage no_eye = *art.CustomPreview(klass, color, Hidden(color, {"eye"}));
        size_t eye_pixels = 0, eye_changed = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (!r.Visible(native, p) || r.PartOf(native, p) != part("eye")) continue;
            ++eye_pixels;
            eye_changed += PartRender::Delta(native, no_eye, p) > 2;
        }
        CHECK(eye_pixels > 20 && eye_changed * 10 >= eye_pixels * 9);
        const PartEffect helmet_left = EffectOn(r, native, *art.CustomPreview(klass, color, Hidden(color, {"eye"})), part("helmet"));
        CHECK(helmet_left.removed * 100 <= helmet_left.pixels * 3);
        // Feather hidden keeps the helmet; the helmet hidden keeps the feathers and the face, and shows the bare head.
        CHECK(unmoved(EffectOn(r, native, *art.CustomPreview(klass, color, Hidden(color, {"feather"})), part("helmet"))));
        const SpriteImage bare = *art.CustomPreview(klass, color, Hidden(color, {"helmet"}));
        CHECK(unmoved(EffectOn(r, native, bare, part("feather"))));
        const PartEffect face = EffectOn(r, native, bare, part("skin"));
        CHECK(face.removed * 100 <= face.pixels * 2 + 2);
        // Headgear hidden: the feathers go and the helmet's place is painted as a bare head of skin, every pixel kept; the
        // eye, the beard, the cape and the rest stay. Hiding the helmet and the feathers one by one does the same.
        CustomLook headgear{true, uint8_t(color), {}};
        SetHeadgear(klass, headgear, true);
        const SpriteImage bald = *art.CustomPreview(klass, color, headgear);
        const PartEffect head = EffectOn(r, native, bald, part("helmet"));
        CHECK(head.pixels > 100 && head.removed * 100 <= head.pixels * 3 && head.moved * 100 >= head.pixels * 50);
        CHECK(drawn(bald, part("feather")) == 0 && bald.rgba == art.CustomPreview(klass, color, Hidden(color, {"helmet", "feather"}))->rgba);
        CustomLook tinted = headgear;
        tinted.SetPartColor("skin", {40, 120, 220});
        const SpriteImage blue = *art.CustomPreview(klass, color, tinted);
        size_t blue_head = 0, head_pixels = 0;
        for (size_t p = 0; p < native.layer.size(); ++p) {
            if (!r.Visible(native, p) || r.PartOf(native, p) != part("helmet")) continue;
            ++head_pixels;
            blue_head += blue.rgba[p * 4 + 2] > blue.rgba[p * 4] + 40;
        }
        CHECK(head_pixels > 0 && blue_head * 100 >= head_pixels * 80); // the bare head is the skin's, in the skin's colour
        for (const char* key : {"beard", "cape", "skin", "wrist_guards", "belt", "boots", "hammers"}) {
            const PartEffect e = EffectOn(r, native, bald, part(key));
            CHECK(e.removed * 100 <= e.pixels * 2 + 2);
        }
        CHECK(unmoved(EffectOn(r, native, bald, part("beard"))) && unmoved(EffectOn(r, native, bald, part("cape"))));
        // Beard hidden keeps the face and the helmet; with the headgear too, a whole bare head with its eye is left.
        const SpriteImage no_beard = *art.CustomPreview(klass, color, Hidden(color, {"beard"}));
        const PartEffect helmet_kept = EffectOn(r, native, no_beard, part("helmet"));
        CHECK(drawn(no_beard, part("helmet")) > 1000 && helmet_kept.removed * 50 <= helmet_kept.pixels && helmet_kept.moved * 100 <= helmet_kept.pixels * 6);
        CustomLook both = headgear;
        both.SetPartHidden("beard", true);
        const SpriteImage bare_head = *art.CustomPreview(klass, color, both);
        CHECK(drawn(bare_head, part("beard")) == 0 && drawn(bare_head, part("feather")) == 0 && drawn(bare_head, part("skin")) > 0);
        const PartEffect bare_eye = EffectOn(r, native, bare_head, part("eye")), bare_helmet = EffectOn(r, native, bare_head, part("helmet"));
        CHECK(bare_eye.removed * 10 <= bare_eye.pixels && bare_helmet.removed * 100 <= bare_helmet.pixels * 3);
        // The bare head does not depend on the helmet's own visibility, and hiding the feathers leaves the eye alone.
        CustomLook headgear_helmet = headgear;
        headgear_helmet.SetPartHidden("helmet", true);
        CHECK(art.CustomPreview(klass, color, headgear_helmet)->rgba == bald.rgba);
        CHECK(unmoved(EffectOn(r, native, *art.CustomPreview(klass, color, Hidden(color, {"feather"})), part("eye"))));
        // Recolouring the helmet changes only the helmet; recolouring the feathers changes only the feathers.
        for (const char* key : {"helmet", "feather"}) {
            const SpriteImage after = *art.CustomPreview(klass, color, Painted(color, {key}, {230, 40, 40}));
            for (const CustomPart& other : CustomPartsOf(klass)) {
                if (other.key == key || other.key == "skin" || other.key == "beard") continue; // soft rims over the face and fur
                CHECK(unmoved(EffectOn(r, native, after, &other)) || EffectOn(r, native, after, &other).pixels == 0);
            }
        }
    }

    // Hashes of the four head looks, kept with the test output.
    const SpriteImage native = *art.Preview(klass, 0);
    CustomLook headgear{true, 0, {}};
    SetHeadgear(klass, headgear, true);
    CustomLook both = headgear;
    both.SetPartHidden("beard", true);
    const std::vector<std::pair<std::string, CustomLook>> judged = {
        {"native", CustomLook{true, 0, {}}}, {"headgear-hidden", headgear}, {"beard-hidden", Hidden(0, {"beard"})}, {"headgear-beard-hidden", both}};
    std::set<uint64_t> hashes;
    std::string record;
    for (const auto& [name, look] : judged) {
        const uint64_t hash = ImageHash(*art.CustomPreview(klass, 0, look));
        art.CustomPreview(klass, 1, Hidden(1, {"cape"}));
        CHECK(ImageHash(*art.CustomPreview(klass, 0, look)) == hash); // the same look draws the same pixels
        hashes.insert(hash);
        char line[96];
        std::snprintf(line, sizeof(line), "Dwarf %s %016llx\n", name.c_str(), static_cast<unsigned long long>(hash));
        record += line;
    }
    CHECK(hashes.size() == judged.size() && hashes.count(ImageHash(native)) == 1);
    std::printf("%s", record.c_str());
    std::error_code ec;
    const fs::path hash_file = fs::temp_directory_path() / "dcp_save_editor_tests" / "dwarf_preview_hashes.txt";
    fs::create_directories(hash_file.parent_path(), ec);
    std::ofstream(hash_file, std::ios::binary | std::ios::trunc) << record;

    // On the atlas, texel by texel: each part's colour, hiding and random colour change only its own texels.
    std::mt19937 random(11);
    for (int color : {0, 2}) {
        const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, color);
        for (const CustomPart& each : CustomPartsOf(klass)) {
            if (each.weapon >= 0) continue;
            const std::string key(each.key);
            for (const CustomLook& look : {Painted(color, {key.c_str()}, {200, 40, 160}), Hidden(color, {key.c_str()})}) {
                const AtlasChange change = ChangeOnAtlas(klass, maps, atlas, look, {&each});
                CHECK(change.inside > 0 && change.inside_changed * 100 >= change.inside * 60 && change.outside_changed == 0);
            }
            CustomLook randomized{true, uint8_t(color), {}};
            randomized.SetPartColor(key, NextRandomColor(random, std::nullopt));
            CHECK(ChangeOnAtlas(klass, maps, atlas, randomized, {&each}).outside_changed == 0);
        }
        CustomLook bald{true, uint8_t(color), {}};
        SetHeadgear(klass, bald, true);
        const AtlasChange head = ChangeOnAtlas(klass, maps, atlas, bald, {part("helmet"), part("feather")});
        CHECK(head.inside > 0 && head.outside_changed == 0);
        // Wrist guards, belt and boots hidden are cleared texel for texel, painted as skin only on the rolled-up body; the
        // skin on the same pieces stays. The helmet hidden keeps every texel, painted as the bare head.
        for (const char* key : {"wrist_guards", "belt", "boots"}) {
            const AtlasChange gear = ChangeOnAtlas(klass, maps, atlas, Hidden(color, {key}), {part(key)});
            CHECK(gear.inside > gear.inside_baked && gear.inside_cleared == gear.inside - gear.inside_baked && gear.outside_changed == 0);
        }
        const AtlasChange helmet = ChangeOnAtlas(klass, maps, atlas, Hidden(color, {"helmet"}), {part("helmet")});
        CHECK(helmet.inside > 0 && helmet.inside_cleared == 0 && helmet.inside_changed * 10 >= helmet.inside * 9 &&
              helmet.outside_changed == 0);
    }

    // All Colors Random gives every part a colour and keeps the base and the visibility.
    CustomLook all{true, 4, {}};
    all.SetPartHidden("beard", true);
    all.RandomizeColors(klass, random);
    CHECK(all.base == 4 && all.Find("beard")->hidden && !all.Find("helmet")->hidden);
    for (const CustomPart& each : CustomPartsOf(klass)) CHECK(all.Find(each.key) && all.Find(each.key)->color);

    // In game: the served atlas draws the preview's pixels.
    CheckServedLook(art, cpk, klass, *select, both);
    CustomLook gear_off = Hidden(0, {"wrist_guards", "belt", "boots"});
    gear_off.SetPartColor("feather", {200, 60, 200});
    CheckServedLook(art, cpk, klass, *select, gear_off);
    CustomLook bare_head{true, 2, {}};
    SetHeadgear(klass, bare_head, true);
    bare_head.SetPartHidden("helmet", true);
    CheckServedLook(art, cpk, klass, *select, bare_head);

    // In game: every quad of the beard, the feathers and the cape, in any pose, is cleared by hiding the part.
    const std::optional<Mbs> game = ParseMbs(cpk.Read(*cpk.Find(GameModelName(klass))));
    CHECK(game.has_value());
    if (!game) return;
    const std::span<const BodySurface> bodies = BodySurfacesOf(klass);
    const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, 0);
    for (const char* key : {"beard", "feather", "cape"}) {
        size_t quads = 0, left = 0;
        CustomLook look = Hidden(0, {key});
        for (size_t b = 0; b < bodies.size(); ++b) {
            const RegionMap& map = maps[b];
            const LookShader shader(klass, look, map, [&](int x, int y) { return atlas.surfaces[b].Texel(x, y); });
            for (const MbsLayer& layer : game->layers) {
                if (layer.texture != bodies[b].texture || !part(key)->OwnsPiece(layer.id)) continue;
                const MbsQuad& q = game->sources[layer.source];
                if (q.center.x < 0.0f || q.center.x > 1.0f || q.center.y < 0.0f || q.center.y > 1.0f) continue;
                const int x = int(q.center.x * float(map.width)), y = int(q.center.y * float(map.height));
                std::array<uint8_t, 4> texel = atlas.surfaces[b].Texel(x, y);
                if (texel[3] < 64 || OwnerOfTexel(klass, map, x, y) != part(key)) continue;
                ++quads;
                shader.ApplyAt(x, y, texel);
                left += texel[3] != 0;
            }
        }
        CHECK(quads > 10 && left == 0);
    }
    // Gameplay poses: the headgear and beard hidden take the helmet away, leave no feather and draw nothing new.
    const std::set<uint32_t> wings(part("feather")->pieces.begin(), part("feather")->pieces.end());
    const std::set<uint32_t> helmets(part("helmet")->pieces.begin(), part("helmet")->pieces.end());
    size_t head = 0, head_changed = 0, feathers = 0, created = 0;
    for (const auto& [animation, frame] : {std::pair{"IDLE", 0}, std::pair{"MOVE_2", 4}, std::pair{"RUN_ATTACK", 3}, std::pair{"BLOWDOWN_3", 2}}) {
        const SpriteImage before = RenderGamePose(cpk, maps, klass, *game, animation, size_t(frame), CustomLook{true, 0, {}});
        const SpriteImage after = RenderGamePose(cpk, maps, klass, *game, animation, size_t(frame), both);
        for (size_t p = 0; p < after.layer.size() && p < before.layer.size(); ++p) {
            if (after.layer[p] != kNoLayer && after.rgba[p * 4 + 3] >= 64 && wings.count(game->layers[after.layer[p]].id)) ++feathers;
            created += after.rgba[p * 4 + 3] > before.rgba[p * 4 + 3] + 8;
            if (before.layer[p] == kNoLayer || before.rgba[p * 4 + 3] < 128 || !helmets.count(game->layers[before.layer[p]].id)) continue;
            ++head;
            head_changed += PartRender::Delta(before, after, p) > 24;
        }
    }
    CHECK(head > 500 && head_changed * 100 >= head * 50 && feathers == 0 && created == 0);
}

// Dwarf: the headgear and the helmet leave the bare head with its face, eye and beard; the gear goes transparent.
void TestDwarfHeadAndGear(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kDwarf;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const PartRender r{art, klass, *select};
    const auto part = [&](const char* key) { return FindCustomPart(klass, key); };
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        // A part's pixels with no other part within `reach` of them: what the preview draws of it alone.
        const auto core_of = [&](const CustomPart* owner, int reach = 2) {
            std::vector<size_t> core;
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (!r.Visible(native, p) || r.PartOf(native, p) != owner) continue;
                const int x = int(p % size_t(native.width)), y = int(p / size_t(native.width));
                bool alone = true;
                for (int dy = -reach; dy <= reach && alone; ++dy) {
                    for (int dx = -reach; dx <= reach && alone; ++dx) {
                        if (x + dx < 0 || y + dy < 0 || x + dx >= native.width || y + dy >= native.height) continue;
                        const size_t beside = size_t(y + dy) * size_t(native.width) + size_t(x + dx);
                        alone = !r.Visible(native, beside) || r.PartOf(native, beside) == owner;
                    }
                }
                if (alone) core.push_back(p);
            }
            return core;
        };
        const auto changed = [&](const SpriteImage& after, const std::vector<size_t>& core) {
            return size_t(std::count_if(core.begin(), core.end(), [&](size_t p) { return PartRender::Delta(native, after, p) > 2; }));
        };
        const auto moved = [&](const SpriteImage& after, const std::vector<size_t>& core) {
            return size_t(std::count_if(core.begin(), core.end(), [&](size_t p) { return PartRender::Delta(native, after, p) > 24; }));
        };
        const auto as_before = [&](const SpriteImage& after, const std::vector<size_t>& core) {
            return size_t(std::count_if(core.begin(), core.end(), [&](size_t p) { return r.Visible(after, p) && PartRender::Delta(native, after, p) <= 8; }));
        };
        const auto still_drawn = [&](const SpriteImage& after, const CustomPart* owner) {
            size_t pixels = 0;
            for (size_t p = 0; p < after.layer.size(); ++p) pixels += r.Visible(after, p) && r.PartOf(after, p) == owner;
            return pixels;
        };
        const auto cleared = [&](const SpriteImage& after, const std::vector<size_t>& core) {
            return size_t(std::count_if(core.begin(), core.end(), [&](size_t p) { return int(after.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]); }));
        };
        const auto see_through = [&](const SpriteImage& after, const std::vector<size_t>& core) {
            return size_t(std::count_if(core.begin(), core.end(), [&](size_t p) {
                return int(after.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]) || r.IdAt(after, p) != r.IdAt(native, p);
            }));
        };
        const std::vector<size_t> helmet = core_of(part("helmet")), feather = core_of(part("feather")), eye = core_of(part("eye"), 1),
                                  beard = core_of(part("beard")), skin = core_of(part("skin"));
        CHECK(helmet.size() > 100 && feather.size() > 100 && eye.size() > 20 && beard.size() > 100 && skin.size() > 100);

        CustomLook headgear{true, uint8_t(color), {}};
        SetHeadgear(klass, headgear, true);
        CustomLook headgear_helmet = headgear;
        headgear_helmet.SetPartHidden("helmet", true);
        for (const CustomLook& look : {headgear, headgear_helmet, Hidden(color, {"helmet"})}) {
            const SpriteImage after = *art.CustomPreview(klass, color, look);
            // The helmet is gone from view, its place kept as the bare head; the face, the eye and the beard stay (the fur's
            // soft edge over the head shows the head through it).
            CHECK(as_before(after, helmet) * 100 <= helmet.size() && cleared(after, helmet) == 0);
            CHECK(changed(after, eye) == 0 && changed(after, skin) == 0 && cleared(after, beard) == 0 && moved(after, beard) * 50 <= beard.size());
            // The feathers go with the headgear and stay with the helmet alone.
            if (HeadgearHidden(klass, look)) CHECK(still_drawn(after, part("feather")) == 0 && cleared(after, feather) * 10 >= feather.size() * 9);
            else CHECK(changed(after, feather) == 0);
        }
        const SpriteImage no_feather = *art.CustomPreview(klass, color, Hidden(color, {"feather"}));
        CHECK(still_drawn(no_feather, part("feather")) == 0 && changed(no_feather, helmet) == 0 && changed(no_feather, eye) == 0);

        // Hidden gear lets what lies behind it show, never a fill painted over its place.
        for (const char* key : {"wrist_guards", "belt", "boots", "hammers"}) {
            const std::vector<size_t> gear = core_of(part(key));
            const SpriteImage after = *art.CustomPreview(klass, color, Hidden(color, {key}));
            CHECK(gear.size() > 50 && see_through(after, gear) == gear.size() && moved(after, skin) * 1000 <= skin.size()); // soft edges
        }
    }
    CustomLook bald{true, 1, {}};
    SetHeadgear(klass, bald, true);
    CheckServedLook(art, cpk, klass, *select, bald);
    CheckServedLook(art, cpk, klass, *select, Hidden(3, {"helmet"}));
    CheckServedLook(art, cpk, klass, *select, Hidden(4, {"wrist_guards", "belt", "boots"}));
}

void TestWizardParts(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kWizard;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const PartRender r{art, klass, *select};
    std::vector<std::string> keys;
    for (const CustomPart& part : CustomPartsOf(klass)) keys.emplace_back(part.key);
    CHECK((keys == std::vector<std::string>{"robe", "hood", "pendant", "hair", "skin", "gloves", "belt", "trousers", "boots", "staff"}));
    const auto part = [&](const char* key) { return FindCustomPart(klass, key); };
    // The scattered pale texels once called Trim are the robe's piping and highlights; the pendant is a piece of its own.
    for (const char* gone : {"cloak", "accents", "trim"}) CHECK(part(gone) == nullptr);
    CHECK(part("pendant")->label == "Pendant" && part("pendant")->OwnsPiece(1503) && !part("robe")->OwnsPiece(1503));
    // Feet are the boots' whole; a leg piece gives its white to the trousers.
    for (const uint32_t foot : {2002u, 2005u, 2006u, 2079u}) CHECK(!part("trousers")->OwnsPiece(foot) && part("boots")->OwnsPiece(foot));
    for (const uint32_t leg : {2000u, 2001u, 2004u}) CHECK(part("trousers")->OwnsPiece(leg));

    // Representative select pieces resolve to their semantic part where the figure is clicked.
    const SpriteImage native0 = *art.Preview(klass, 0);
    const auto all_of = [&](std::initializer_list<uint32_t> ids, const char* key, size_t percent) {
        size_t pixels = 0, hits = 0;
        for (size_t p = 0; p < native0.layer.size(); ++p) {
            if (!r.Visible(native0, p) || std::find(ids.begin(), ids.end(), r.IdAt(native0, p)) == ids.end()) continue;
            ++pixels;
            hits += r.PartOf(native0, p) == part(key);
        }
        CHECK(pixels > 50 && hits * 100 >= pixels * percent);
    };
    all_of({200, 208}, "hair", 99);
    all_of({0}, "skin", 70);
    all_of({1507, 1588}, "gloves", 99);
    all_of({1001}, "belt", 95);
    all_of({2002, 2005}, "boots", 99);
    all_of({2000}, "trousers", 99);
    all_of({2512, 2518, 1000}, "robe", 99);
    all_of({1503}, "pendant", 99);
    all_of({5013}, "staff", 99);

    const auto drawn = [&](const SpriteImage& image, const CustomPart* owner) {
        size_t n = 0;
        for (size_t p = 0; p < image.layer.size(); ++p) n += r.Visible(image, p) && r.PartOf(image, p) == owner;
        return n;
    };
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        // Pairwise: a strong colour on A moves A and no pixel of any other part B; hiding A removes A and nothing of B.
        // A neighbour filtered with A along their edge, or drawn translucent over it, blends with it: a neighbour pixel
        // counts only away from A's rim and where hiding A leaves it unchanged.
        for (const CustomPart& painted : CustomPartsOf(klass)) {
            const std::string key(painted.key);
            const SpriteImage after = *art.CustomPreview(klass, color, Painted(color, {key.c_str()}, {0, 255, 64}));
            const SpriteImage without = *art.CustomPreview(klass, color, Hidden(color, {key.c_str()}));
            const PartEffect own = EffectOn(r, native, after, &painted);
            CHECK(own.pixels > 10 && own.moved * 100 >= own.pixels * 80 && own.removed == 0);
            const PartEffect gone = EffectOn(r, native, without, &painted);
            CHECK(drawn(without, &painted) * 50 <= gone.pixels + 50 && Damage(r, native, without, [](uint32_t, size_t) { return true; }).created == 0);
            std::vector<uint8_t> rim(native.layer.size(), 0);
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (!r.Visible(native, p) || r.PartOf(native, p) != &painted) continue;
                const int x = int(p % size_t(native.width)), y = int(p / size_t(native.width));
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (x + dx >= 0 && y + dy >= 0 && x + dx < native.width && y + dy < native.height) {
                            rim[size_t(y + dy) * size_t(native.width) + size_t(x + dx)] = 1;
                        }
                    }
                }
            }
            for (const CustomPart& other : CustomPartsOf(klass)) {
                if (&other == &painted) continue;
                size_t pixels = 0, leaked = 0, removed = 0;
                for (size_t p = 0; p < native.layer.size(); ++p) {
                    if (!r.Visible(native, p) || r.PartOf(native, p) != &other) continue;
                    ++pixels;
                    const bool blended = rim[p] || PartRender::Delta(native, without, p) > 2;
                    leaked += !blended && PartRender::Delta(native, after, p) > 24;
                    removed += !rim[p] && int(without.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]);
                }
                CHECK(pixels > 0 && leaked * 100 <= pixels && removed * 100 <= pixels);
            }
        }
        // Trousers and boots share leg pieces and nothing else: each colour and each hiding leaves the other native.
        const SpriteImage red_trousers = *art.CustomPreview(klass, color, Painted(color, {"trousers"}, {230, 20, 20}));
        const SpriteImage blue_boots = *art.CustomPreview(klass, color, Painted(color, {"boots"}, {20, 40, 230}));
        const SpriteImage no_trousers = *art.CustomPreview(klass, color, Hidden(color, {"trousers"}));
        const SpriteImage no_boots = *art.CustomPreview(klass, color, Hidden(color, {"boots"}));
        const auto untouched = [&](const SpriteImage& after, const char* key) {
            size_t pixels = 0, moved = 0;
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (!r.Visible(native, p) || r.PartOf(native, p) != part(key)) continue;
                ++pixels;
                moved += PartRender::Delta(native, after, p) > 24;
            }
            return pixels > 100 && moved * 100 <= pixels * 2; // their shared seam only
        };
        CHECK(untouched(red_trousers, "boots") && untouched(no_trousers, "boots"));
        CHECK(untouched(blue_boots, "trousers") && untouched(no_boots, "trousers"));
        // Hair hidden leaves the face whole.
        const SpriteImage bald = *art.CustomPreview(klass, color, Hidden(color, {"hair"}));
        CHECK(EffectOn(r, native, bald, part("skin")).removed * 100 <= EffectOn(r, native, bald, part("skin")).pixels * 3);
        // Headgear: the hood goes; face, hair, gloves, staff and the robe's body stay.
        CustomLook hood{true, uint8_t(color), {}};
        SetHeadgear(klass, hood, true);
        const SpriteImage no_hood = *art.CustomPreview(klass, color, hood);
        CHECK(no_hood.rgba != native.rgba);
        for (const char* key : {"skin", "hair", "gloves", "belt", "boots", "staff"}) {
            const PartEffect e = EffectOn(r, native, no_hood, part(key));
            CHECK(e.pixels > 0 && e.removed * 100 <= e.pixels * 2);
        }
        CHECK(drawn(no_hood, part("robe")) * 10 >= drawn(native, part("robe")) * 9);
    }

    // On the atlas the game is served, texel by texel and in every preset: A's colour and A's hiding change A's texels only.
    const std::vector<RegionMap>& maps = *art.Regions(klass);
    for (int color = 0; color < kNativeColorCount; ++color) {
        const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, color);
        for (const CustomPart& each : CustomPartsOf(klass)) {
            if (each.weapon >= 0) continue;
            const std::string key(each.key);
            for (const CustomLook& look : {Painted(color, {key.c_str()}, {0, 255, 64}), Hidden(color, {key.c_str()})}) {
                const AtlasChange change = ChangeOnAtlas(klass, maps, atlas, look, {&each});
                CHECK(change.inside > 0 && change.inside_changed * 100 >= change.inside * 90 && change.outside_changed == 0);
            }
        }
    }
    // The staff is its own texture: no body look touches it, and its look touches no body texel.
    const std::vector<uint8_t> staff_pack = cpk.Read(*cpk.Find(WeaponAtlasName(klass, WeaponTexturesOf(klass)[0])));
    CustomLook body_only = Hidden(0, {"robe", "pendant", "hair", "skin", "gloves", "belt", "trousers", "boots"});
    CHECK(CustomizeWeapon(staff_pack, klass, 0, body_only) == staff_pack);
    CHECK(ChangeOnAtlas(klass, maps, ReadBodyAtlas(cpk, klass, 0), Painted(0, {"staff"}), {}).outside_changed == 0);

    // All Colors Random: every part its own colour; base, visibility and headgear kept; any part still hides after it.
    CustomLook all{true, 2, {}};
    SetHeadgear(klass, all, true);
    all.SetPartHidden("belt", true);
    std::mt19937 random(21);
    all.RandomizeColors(klass, random);
    CHECK(all.base == 2 && HeadgearHidden(klass, all) && all.Find("belt")->hidden && !all.Find("robe")->hidden);
    std::set<std::tuple<int, int, int>> colors;
    for (const CustomPart& each : CustomPartsOf(klass)) {
        CHECK(all.Find(each.key) && all.Find(each.key)->color);
        if (all.Find(each.key) && all.Find(each.key)->color) colors.insert({all.Find(each.key)->color->r, all.Find(each.key)->color->g, all.Find(each.key)->color->b});
    }
    CHECK(colors.size() == CustomPartsOf(klass).size());
    for (const CustomPart& each : CustomPartsOf(klass)) {
        CustomLook hidden = all;
        hidden.SetPartHidden(each.key, true);
        CHECK(drawn(*art.CustomPreview(klass, 2, hidden), &each) * 50 <= drawn(native0, &each) + 50);
    }

    // In game: the served atlas draws the preview's pixels.
    CustomLook mixed = Hidden(0, {"robe", "hair"});
    mixed.SetPartColor("trousers", {230, 20, 20});
    mixed.SetPartColor("boots", {20, 40, 230});
    mixed.SetPartColor("pendant", {240, 200, 30});
    CheckServedLook(art, cpk, klass, *select, mixed);

    // Gameplay poses: the trousers' colour never reaches a foot, the boots' never a trouser piece; hiding the hair clears
    // every hair quad; spell effects keep their colours under any look.
    const std::optional<Mbs> game = ParseMbs(cpk.Read(*cpk.Find(GameModelName(klass))));
    CHECK(game.has_value());
    if (!game) return;
    const std::set<uint32_t> legs(part("trousers")->pieces.begin(), part("trousers")->pieces.end());
    size_t foot_pixels = 0, foot_moved = 0, trouser_pixels = 0, trouser_moved = 0;
    for (const auto& [animation, frame] : {std::pair{"IDLE", 0}, std::pair{"MOVE_2", 4}, std::pair{"RUN_ATTACK", 3}}) {
        const SpriteImage before = RenderGamePose(cpk, maps, klass, *game, animation, size_t(frame), CustomLook{true, 0, {}});
        const SpriteImage reds = RenderGamePose(cpk, maps, klass, *game, animation, size_t(frame), Painted(0, {"trousers"}, {230, 20, 20}));
        const SpriteImage blues = RenderGamePose(cpk, maps, klass, *game, animation, size_t(frame), Painted(0, {"boots"}, {20, 40, 230}));
        for (size_t p = 0; p < before.layer.size(); ++p) {
            if (before.layer[p] == kNoLayer || before.rgba[p * 4 + 3] < 128 || before.texture[p] != 0) continue;
            const uint32_t id = game->layers[before.layer[p]].id;
            if (id < 2000 || id > 2099) continue;
            if (!legs.count(id)) {
                ++foot_pixels;
                foot_moved += PartRender::Delta(before, reds, p) > 24;
            } else if (PartRender::Delta(before, reds, p) > 24) {
                ++trouser_pixels;
                trouser_moved += PartRender::Delta(before, blues, p) > 24;
            }
        }
    }
    CHECK(foot_pixels > 200 && foot_moved * 100 <= foot_pixels * 2 && trouser_pixels > 200 && trouser_moved * 100 <= trouser_pixels * 2);
    const RegionMap& map = maps.front();
    const FtxSurface atlas = *ReadFtxSurface(cpk.Read(*cpk.Find(AtlasName(klass, 0))), 0);
    const LookShader hairless(klass, Hidden(0, {"hair"}), map, [&](int x, int y) { return atlas.Texel(x, y); });
    CustomLook every{true, 0, {}};
    std::mt19937 seeded(5);
    every.RandomizeColors(klass, seeded);
    const LookShader painted(klass, every, map, [&](int x, int y) { return atlas.Texel(x, y); });
    size_t hair_quads = 0, hair_left = 0, effect_quads = 0, effect_changed = 0;
    for (const MbsLayer& layer : game->layers) {
        if (layer.texture != 0) continue;
        const MbsQuad& q = game->sources[layer.source];
        if (q.center.x < 0.0f || q.center.x > 1.0f || q.center.y < 0.0f || q.center.y > 1.0f) continue;
        const int x = int(q.center.x * float(map.width)), y = int(q.center.y * float(map.height));
        std::array<uint8_t, 4> texel = atlas.Texel(x, y);
        if (texel[3] < 64) continue;
        if (layer.id >= 200 && layer.id < 300) {
            ++hair_quads;
            hairless.ApplyAt(x, y, texel);
            hair_left += texel[3] != 0;
        } else if (layer.id >= 1200 && layer.id <= 1222) {
            ++effect_quads;
            const std::array<uint8_t, 4> before = texel;
            painted.ApplyAt(x, y, texel);
            effect_changed += texel != before;
        }
    }
    CHECK(hair_quads > 100 && hair_left == 0);
    CHECK(effect_quads > 10 && effect_changed == 0);
}

void TestElfParts(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kElf;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const PartRender r{art, klass, *select};
    std::vector<std::string> keys;
    for (const CustomPart& part : CustomPartsOf(klass)) keys.emplace_back(part.key);
    CHECK((keys == std::vector<std::string>{"hood", "hair", "skin", "eye", "tunic", "belt", "collar", "shorts", "gloves", "laces", "boots",
                                            "quiver", "arrows", "bow"}));
    const auto part = [&](const char* key) { return FindCustomPart(klass, key); };
    // No vague grab-bags: Accessories and Leggings are gone, Hair and Skin are apart, Bow, Quiver and Arrows are three.
    for (const char* gone : {"accessories", "leggings"}) CHECK(part(gone) == nullptr);
    CHECK(part("eye")->label == "Eyes" && part("skin")->mark == PaintedMark::kSkinTone);

    // Representative select pieces resolve to their semantic part where the figure is clicked.
    const SpriteImage native0 = *art.Preview(klass, 0);
    const auto all_of = [&](std::initializer_list<uint32_t> ids, const char* key, size_t percent) {
        size_t pixels = 0, hits = 0;
        for (size_t p = 0; p < native0.layer.size(); ++p) {
            if (!r.Visible(native0, p) || std::find(ids.begin(), ids.end(), r.IdAt(native0, p)) == ids.end()) continue;
            ++pixels;
            hits += r.PartOf(native0, p) == part(key);
        }
        CHECK(pixels > 50 && hits * 100 >= pixels * percent);
    };
    all_of({1500, 1510, 1532}, "hood", 97);
    all_of({10, 11}, "hair", 90);
    all_of({503, 504}, "skin", 80);
    all_of({1000, 1002}, "tunic", 90);
    all_of({1003}, "belt", 80);
    all_of({500}, "collar", 99);
    all_of({505}, "gloves", 99);
    all_of({514, 518}, "boots", 70);
    all_of({3000}, "quiver", 99);
    all_of({4000, 4100, 4200, 4400}, "arrows", 99);
    all_of({5000, 5002}, "bow", 99);
    // The bare thighs between shorts and boots are skin, and the eyes are their own part.
    size_t thigh_skin = 0, eye_pixels = 0;
    for (size_t p = 0; p < native0.layer.size(); ++p) {
        if (!r.Visible(native0, p)) continue;
        const uint32_t id = r.IdAt(native0, p);
        thigh_skin += (id == 512 || id == 516) && r.PartOf(native0, p) == part("skin");
        eye_pixels += id == 0 && r.PartOf(native0, p) == part("eye");
    }
    CHECK(thigh_skin > 300 && eye_pixels > 20);

    const auto drawn = [&](const SpriteImage& image, const CustomPart* owner) {
        size_t n = 0;
        for (size_t p = 0; p < image.layer.size(); ++p) n += r.Visible(image, p) && r.PartOf(image, p) == owner;
        return n;
    };
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        for (const CustomPart& painted : CustomPartsOf(klass)) {
            const SpriteImage after =
                *art.CustomPreview(klass, color, Painted(color, {std::string(painted.key).c_str()}, {0, 255, 64}));
            const PartEffect own = EffectOn(r, native, after, &painted);
            CHECK(own.pixels > 20 && own.moved * 100 >= own.pixels * 75 && own.removed == 0);
        }
        // Hiding takes only the part away and shows the native art behind it.
        for (const char* key : {"hood", "hair", "collar", "quiver", "arrows", "bow"}) {
            const SpriteImage after = *art.CustomPreview(klass, color, Hidden(color, {key}));
            CHECK(drawn(after, part(key)) <= 2); // a filtered rim texel at most
            CHECK(Damage(r, native, after, [](uint32_t, size_t) { return true; }).created == 0);
            for (const CustomPart& other : CustomPartsOf(klass)) {
                if (&other == part(key)) continue;
                const PartEffect e = EffectOn(r, native, after, &other);
                CHECK(e.pixels == 0 || e.removed * 100 <= e.pixels * 8); // the fingers round the bow grip blend with it
            }
        }
        // Headgear: the hood goes; face, hair, eyes and the rest of the body stay.
        CustomLook hood{true, uint8_t(color), {}};
        SetHeadgear(klass, hood, true);
        const SpriteImage no_hood = *art.CustomPreview(klass, color, hood);
        CHECK(no_hood.rgba != native.rgba);
        for (const char* key : {"skin", "eye", "hair", "tunic", "boots", "bow", "quiver", "arrows"}) {
            const PartEffect e = EffectOn(r, native, no_hood, part(key));
            CHECK(e.pixels > 0 && e.removed * 100 <= e.pixels * 5); // the cape's rim shares texels with its neighbours
        }
        // Every one of the 14 parts: Hidden clears its own pixels and no other part's (away from its rim, where they
        // filter together); Shown again, or Reset Part, gives back the native preview.
        for (const CustomPart& hidden_part : CustomPartsOf(klass)) {
            const std::string key(hidden_part.key);
            const SpriteImage after = *art.CustomPreview(klass, color, Hidden(color, {key.c_str()}));
            CHECK(drawn(native, &hidden_part) > 0 && drawn(after, &hidden_part) * 20 <= drawn(native, &hidden_part) + 20);
            std::vector<uint8_t> rim(native.layer.size(), 0);
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (!r.Visible(native, p) || r.PartOf(native, p) != &hidden_part) continue;
                const int x = int(p % size_t(native.width)), y = int(p / size_t(native.width));
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (x + dx >= 0 && y + dy >= 0 && x + dx < native.width && y + dy < native.height) {
                            rim[size_t(y + dy) * size_t(native.width) + size_t(x + dx)] = 1;
                        }
                    }
                }
            }
            for (const CustomPart& other : CustomPartsOf(klass)) {
                if (&other == &hidden_part) continue;
                size_t pixels = 0, removed = 0;
                for (size_t p = 0; p < native.layer.size(); ++p) {
                    if (!r.Visible(native, p) || r.PartOf(native, p) != &other || rim[p]) continue;
                    ++pixels;
                    removed += int(after.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]);
                }
                CHECK(removed * 100 <= pixels * 2 + 2);
            }
            CustomLook shown = Hidden(color, {key.c_str()});
            shown.SetPartHidden(key, false);
            CHECK(art.CustomPreview(klass, color, shown)->rgba == native.rgba);
            CustomLook reset = Painted(color, {key.c_str()}, {255, 0, 128});
            reset.SetPartHidden(key, true);
            reset.ResetPart(key);
            CHECK(reset.Find(key) == nullptr && art.CustomPreview(klass, color, reset)->rgba == native.rgba);
        }
        // Belt, shorts, laces and boots leave no fragment of themselves (their rim filters with what they lie on), and each
        // leaves the core of its neighbour whole: the tunic under the belt, the laces on a hidden boot, the boot under
        // hidden laces.
        const auto core_kept = [&](const SpriteImage& after, const CustomPart* kept) {
            const size_t w = size_t(native.width);
            size_t pixels = 0, removed = 0;
            for (size_t p = w; p + w < native.layer.size(); ++p) {
                const bool core = r.Visible(native, p) && r.PartOf(native, p) == kept && r.PartOf(native, p - 1) == kept &&
                                  r.PartOf(native, p + 1) == kept && r.PartOf(native, p - w) == kept && r.PartOf(native, p + w) == kept;
                if (!core) continue;
                ++pixels;
                removed += int(after.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]);
            }
            return pixels > 20 && removed * 100 <= pixels * 2;
        };
        for (const auto& [gone, kept] : {std::pair{"belt", "tunic"}, std::pair{"shorts", "tunic"}, std::pair{"boots", "laces"},
                                         std::pair{"laces", "boots"}}) {
            const SpriteImage after = *art.CustomPreview(klass, color, Hidden(color, {gone}));
            CHECK(drawn(after, part(gone)) * 100 <= drawn(native, part(gone)) * 3 && core_kept(after, part(kept)));
        }
    }
    // On the atlas the game is served, in every preset: hiding a part clears exactly its own texels.
    for (int color = 0; color < kNativeColorCount; ++color) {
        const BodyAtlas atlas = ReadBodyAtlas(cpk, klass, color);
        for (const CustomPart& each : CustomPartsOf(klass)) {
            if (each.weapon >= 0) continue;
            const AtlasChange change = ChangeOnAtlas(klass, *art.Regions(klass), atlas, Hidden(color, {std::string(each.key).c_str()}), {&each});
            CHECK(change.inside > 0 && change.inside_cleared == change.inside && change.outside_changed == 0);
        }
    }
    CustomLook served = Hidden(0, {"skin", "belt", "laces"});
    served.SetPartColor("boots", {30, 200, 90});
    CheckServedLook(art, cpk, klass, *SelectModel(cpk, klass), served);

    // In the atlas, a part's colour changes no texel another part owns, on either surface it paints.
    const RegionMap& map = art.Regions(klass)->front();
    const FtxSurface base = *ReadFtxSurface(cpk.Read(*cpk.Find(AtlasName(klass, 0))), 0);
    for (const CustomPart& painted : CustomPartsOf(klass)) {
        if (painted.weapon >= 0) continue;
        const LookShader shader(klass, Painted(0, {std::string(painted.key).c_str()}, {0, 255, 64}), map,
                                [&](int x, int y) { return base.Texel(x, y); });
        size_t own = 0, foreign = 0;
        for (int y = 0; y < map.height; y += 2) {
            for (int x = 0; x < map.width; x += 2) {
                std::array<uint8_t, 4> texel = base.Texel(x, y);
                if (!texel[3]) continue;
                const std::array<uint8_t, 4> before = texel;
                shader.ApplyAt(x, y, texel);
                if (texel == before) continue;
                const uint16_t pieces = map.Pieces(x, y);
                const CustomPart* owner = nullptr;
                for (const CustomPart& candidate : CustomPartsOf(klass)) {
                    if (const uint16_t bit = PieceBitOf(klass, candidate); bit && (pieces & bit)) owner = &candidate;
                }
                if (!pieces) owner = PartOfRegion(klass, map.At(x, y));
                if (owner == &painted) ++own;
                else ++foreign;
            }
        }
        CHECK(own > 50 && foreign == 0);
    }
}

// Elf materials told apart by the game's own presets, independently of the part masks: what each base colour paints a
// texel with says which garment it is.
enum class ElfMaterial { kUnknown, kBelt, kTunic, kShorts, kSkin, kBoots, kLaces, kTrim };

struct ElfPresets {
    std::vector<BodyAtlas> atlases;
    std::array<std::array<uint8_t, 4>, kNativeColorCount> At(int x, int y) const {
        std::array<std::array<uint8_t, 4>, kNativeColorCount> texels{};
        for (size_t p = 0; p < texels.size(); ++p) texels[p] = atlases[p].surfaces[0].Texel(x, y);
        return texels;
    }
};

// Texels next to transparency or to another part are left out: the preview filters them together.
ElfMaterial ElfMaterialOf(const ElfPresets& presets, const RegionMap& map, int x, int y) {
    const FtxSurface& first = presets.atlases[0].surfaces[0];
    const CustomPart* owner = OwnerOfTexel(CharacterClass::kElf, map, x, y);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (x + dx < 0 || y + dy < 0 || x + dx >= first.width() || y + dy >= first.height()) return ElfMaterial::kUnknown;
            if (first.Texel(x + dx, y + dy)[3] < 200 || OwnerOfTexel(CharacterClass::kElf, map, x + dx, y + dy) != owner) {
                return ElfMaterial::kUnknown;
            }
        }
    }
    const auto t = presets.At(x, y);
    const auto luma = [](const std::array<uint8_t, 4>& c) { return Luma(c[0], c[1], c[2]); };
    float mean[3] = {};
    for (const auto& c : t) {
        for (size_t k = 0; k < 3; ++k) mean[k] += float(c[k]) / float(t.size());
    }
    float drift = 0.0f;
    for (const auto& c : t) {
        for (size_t k = 0; k < 3; ++k) drift = std::max(drift, std::fabs(float(c[k]) - mean[k]));
    }
    drift = drift * 100.0f / ((mean[0] + mean[1] + mean[2]) / 3.0f + 40.0f);
    const std::string_view key = owner ? owner->key : std::string_view{};
    if (key == "belt" || key == "tunic") {
        if (drift <= 10.0f && luma(t[0]) >= 40.0f) return ElfMaterial::kBelt; // leather every preset paints alike
        if (drift >= 30.0f) return ElfMaterial::kTunic;                           // cloth each preset dyes its own colour
        return ElfMaterial::kUnknown;
    }
    if (key != "shorts" && key != "skin" && key != "boots" && key != "laces") return ElfMaterial::kUnknown;
    const auto ratio = [](const std::array<uint8_t, 4>& c, size_t a, size_t b) { return float(c[a]) / std::max(1.0f, float(c[b])); };
    if (luma(t[0]) >= 30.0f && t[4][1] >= t[4][0] + 10 && t[2][2] >= t[2][1] + 10) return ElfMaterial::kLaces; // green, mauve
    if (luma(t[0]) >= 60.0f && ratio(t[1], 0, 1) >= 1.8f && ratio(t[1], 2, 1) <= 0.5f && ratio(t[3], 0, 1) < 1.8f) {
        return ElfMaterial::kSkin; // deep orange in preset 2, golden in preset 4
    }
    if (luma(t[0]) >= 30.0f && (ratio(t[3], 0, 1) >= 2.0f || t[3][2] > t[3][1] + 3)) {
        // Red or purple leather; the trim is the cuff's own leather, a light line of it the laces part owns.
        return key == "laces" ? ElfMaterial::kTrim : ElfMaterial::kBoots;
    }
    // Shorts: leather the third preset darkens, or cloth it paints blue-grey; the light fold of a cuff is neither.
    const bool shorts_dye = luma(t[2]) <= luma(t[0]) * 0.7f || t[2][2] >= t[2][1];
    if (luma(t[0]) >= 50.0f && shorts_dye && ratio(t[1], 0, 1) < 1.3f && ratio(t[3], 0, 1) < 1.5f && t[3][2] < t[3][1]) {
        return ElfMaterial::kShorts;
    }
    return ElfMaterial::kUnknown;
}

const char* ElfMaterialPart(ElfMaterial material) {
    switch (material) {
    case ElfMaterial::kBelt: return "belt";
    case ElfMaterial::kTunic: return "tunic";
    case ElfMaterial::kShorts: return "shorts";
    case ElfMaterial::kSkin: return "skin";
    case ElfMaterial::kBoots: return "boots";
    case ElfMaterial::kLaces:
    case ElfMaterial::kTrim: return "laces";
    case ElfMaterial::kUnknown: break;
    }
    return "";
}

void TestElfMaterials(CharacterArt& art, CpkArchive& cpk) {
    const CharacterClass klass = CharacterClass::kElf;
    const std::optional<Mbs> select = SelectModel(cpk, klass);
    CHECK(select && art.Regions(klass));
    if (!select || !art.Regions(klass)) return;
    const RegionMap& map = art.Regions(klass)->front();
    ElfPresets presets;
    for (int color = 0; color < kNativeColorCount; ++color) presets.atlases.push_back(ReadBodyAtlas(cpk, klass, color));
    CHECK(presets.atlases[0].surfaces[0].width() == map.width && presets.atlases[0].surfaces[0].height() == map.height);
    const auto part = [&](const char* key) { return FindCustomPart(klass, key); };

    // Over the whole atlas, every pose of the game: each material belongs to its part.
    std::vector<ElfMaterial> material(size_t(map.width) * size_t(map.height), ElfMaterial::kUnknown);
    std::map<ElfMaterial, std::pair<size_t, size_t>> owned; // texels, texels the material's part owns
    for (int y = 1; y + 1 < map.height; ++y) {
        for (int x = 1; x + 1 < map.width; ++x) {
            if (!map.At(x, y)) continue;
            const CustomPart* owner = OwnerOfTexel(klass, map, x, y);
            const ElfMaterial found = ElfMaterialOf(presets, map, x, y);
            material[size_t(y) * size_t(map.width) + size_t(x)] = found;
            if (found == ElfMaterial::kUnknown) continue;
            auto& [texels, right] = owned[found];
            ++texels;
            right += owner == part(ElfMaterialPart(found));
        }
    }
    CHECK(owned.size() == 7);
    // No texel belongs to two parts.
    CHECK(std::none_of(map.pieces.begin(), map.pieces.end(), [](uint16_t v) { return std::popcount(v) > 1; }));
    CHECK(owned[ElfMaterial::kTrim].first * 100 <= owned[ElfMaterial::kBoots].first * 8); // a line on the cuff, not the boot
    for (const auto& [found, counts] : owned) {
        CHECK(counts.first > 500 && counts.second * 1000 >= counts.first * 995);
        if (counts.second * 1000 < counts.first * 995) std::printf("  %s: %zu of %zu owned\n", ElfMaterialPart(found), counts.second, counts.first);
    }

    // In the preview, in every preset: a hidden part leaves no pixel of its material and takes none of a neighbour's,
    // and its colour, picked or random, moves no pixel of a neighbour's.
    const PartRender r{art, klass, *select};
    const auto material_at = [&](const SpriteImage& image, size_t p) {
        if (!r.Visible(image, p) || image.texture[p] != 0) return ElfMaterial::kUnknown;
        return material[image.texel[p]];
    };
    std::mt19937 random(0xF2A9C);
    for (int color = 0; color < kNativeColorCount; ++color) {
        const SpriteImage native = *art.Preview(klass, color);
        // Pixels still drawn with a texel of the material.
        const auto left = [&](const SpriteImage& image, ElfMaterial gone) {
            size_t pixels = 0;
            for (size_t p = 0; p < image.layer.size(); ++p) pixels += material_at(image, p) == gone;
            return pixels;
        };
        // Pixels within two of a part's own, where the preview filters its edge into what lies beside it.
        const auto rim_of = [&](const CustomPart* owner) {
            std::vector<uint8_t> rim(native.layer.size(), 0);
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (!r.Visible(native, p) || r.PartOf(native, p) != owner) continue;
                const int x = int(p % size_t(native.width)), y = int(p / size_t(native.width));
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (x + dx >= 0 && y + dy >= 0 && x + dx < native.width && y + dy < native.height) {
                            rim[size_t(y + dy) * size_t(native.width) + size_t(x + dx)] = 1;
                        }
                    }
                }
            }
            return rim;
        };
        const auto removed = [&](const SpriteImage& after, ElfMaterial kept, const std::vector<uint8_t>& rim) {
            size_t pixels = 0, gone = 0;
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (material_at(native, p) != kept || rim[p]) continue;
                ++pixels;
                gone += int(after.rgba[p * 4 + 3]) + 8 < int(native.rgba[p * 4 + 3]);
            }
            return std::pair{pixels, gone};
        };
        const auto moved = [&](const SpriteImage& after, ElfMaterial kept, const std::vector<uint8_t>& rim) {
            size_t pixels = 0, changed = 0;
            for (size_t p = 0; p < native.layer.size(); ++p) {
                if (material_at(native, p) != kept || rim[p]) continue;
                ++pixels;
                changed += PartRender::Delta(native, after, p) > 1;
            }
            return std::pair{pixels, changed};
        };
        struct Case {
            const char* hidden;
            std::vector<ElfMaterial> gone;
            std::vector<ElfMaterial> kept;
        };
        const std::vector<Case> cases = {
            {"belt", {ElfMaterial::kBelt}, {ElfMaterial::kTunic, ElfMaterial::kSkin, ElfMaterial::kShorts}},
            {"shorts", {ElfMaterial::kShorts}, {ElfMaterial::kSkin, ElfMaterial::kTunic, ElfMaterial::kBelt, ElfMaterial::kBoots, ElfMaterial::kLaces, ElfMaterial::kTrim}},
            {"laces", {ElfMaterial::kLaces, ElfMaterial::kTrim}, {ElfMaterial::kBoots, ElfMaterial::kSkin, ElfMaterial::kShorts}},
            {"boots", {ElfMaterial::kBoots}, {ElfMaterial::kLaces, ElfMaterial::kTrim, ElfMaterial::kSkin, ElfMaterial::kShorts}}};
        for (const Case& c : cases) {
            const SpriteImage after = *art.CustomPreview(klass, color, Hidden(color, {c.hidden}));
            for (const ElfMaterial gone : c.gone) {
                CHECK(left(native, gone) > 20 && left(after, gone) == 0);
                if (left(after, gone)) std::printf("  colour %d %s hidden leaves %zu %s pixels\n", color, c.hidden, left(after, gone), ElfMaterialPart(gone));
            }
            const std::vector<uint8_t> rim = rim_of(part(c.hidden));
            for (const ElfMaterial kept : c.kept) {
                const auto [pixels, gone] = removed(after, kept, rim);
                CHECK(gone == 0);
                if (gone) std::printf("  colour %d %s hidden takes %zu of %zu %s pixels\n", color, c.hidden, gone, pixels, ElfMaterialPart(kept));
            }
        }
        // Colour, picked or random, moves the part's own material and no pixel of any other.
        const ElfMaterial all[] = {ElfMaterial::kBelt, ElfMaterial::kTunic, ElfMaterial::kShorts, ElfMaterial::kSkin,
                                   ElfMaterial::kBoots, ElfMaterial::kLaces, ElfMaterial::kTrim};
        for (const char* painted : {"belt", "shorts", "laces", "boots"}) {
            const std::vector<uint8_t> rim = rim_of(part(painted));
            for (const Rgb value : {Rgb{0, 255, 64}, NextRandomColor(random, std::nullopt), NextRandomColor(random, std::nullopt)}) {
                const SpriteImage after = *art.CustomPreview(klass, color, Painted(color, {painted}, value));
                for (const ElfMaterial other : all) {
                    const bool own = ElfMaterialPart(other) == std::string_view(painted);
                    const auto [pixels, changed] = moved(after, other, own ? std::vector<uint8_t>(rim.size(), 0) : rim);
                    if (own) {
                        CHECK(pixels > 20 && changed * 10 >= pixels * 9);
                        continue;
                    }
                    CHECK(changed == 0);
                    if (changed) std::printf("  colour %d %s colour moves %zu of %zu %s pixels\n", color, painted, changed, pixels, ElfMaterialPart(other));
                }
            }
        }
        // In the atlas the game is served: the hidden part's texels are transparent to the last bit, with the colour of
        // what is around them, and every other texel keeps its alpha.
        for (const char* hidden : {"belt", "shorts", "laces", "boots"}) {
            const uint16_t bit = PieceBitOf(klass, *part(hidden));
            const std::optional<std::vector<uint8_t>> served = CustomizeAtlas(presets.atlases[size_t(color)].pack, *art.Regions(klass), klass, Hidden(color, {hidden}));
            CHECK(served.has_value());
            if (!served) continue;
            const FtxSurface after = *ReadFtxSurface(*served, 0);
            const FtxSurface& before = presets.atlases[size_t(color)].surfaces[0];
            size_t mine = 0, shown = 0, black = 0, others_faded = 0;
            for (int y = 1; y + 1 < map.height; y += 2) {
                for (int x = 1; x + 1 < map.width; x += 2) {
                    const std::array<uint8_t, 4> was = before.Texel(x, y), now = after.Texel(x, y);
                    if (!was[3]) continue;
                    if (map.Pieces(x, y) & bit) {
                        ++mine;
                        shown += now[3] != 0;
                        bool beside_seen = false; // a lit texel of another part beside it, whose edge its colour would tint
                        for (int dy = -1; dy <= 1; ++dy) {
                            for (int dx = -1; dx <= 1; ++dx) {
                                const std::array<uint8_t, 4> beside = before.Texel(x + dx, y + dy);
                                beside_seen = beside_seen || (!(map.Pieces(x + dx, y + dy) & bit) && beside[3] == 255 && Luma(beside[0], beside[1], beside[2]) >= 40.0f);
                            }
                        }
                        black += beside_seen && now[0] + now[1] + now[2] == 0 && was[0] + was[1] + was[2] > 0;
                    } else {
                        others_faded += was[3] == 255 && now[3] < 240;
                    }
                }
            }
            CHECK(mine > 1000 && shown == 0 && black == 0 && others_faded == 0);
            if (shown || black || others_faded) std::printf("  colour %d %s served: %zu shown, %zu black, %zu faded\n", color, hidden, shown, black, others_faded);
        }
    }
    // The atlas the game is served draws the same.
    CheckServedLook(art, cpk, klass, *select, Hidden(0, {"belt", "shorts", "laces"}));
    CheckServedLook(art, cpk, klass, *select, Hidden(3, {"boots"}));
}

void TestClassWeapons(CharacterArt& art) {
    const std::map<CharacterClass, std::vector<std::string>> expected = {
        {CharacterClass::kFighter, {"Sword", "Shield"}}, {CharacterClass::kAmazon, {"Axe"}},       {CharacterClass::kElf, {"Bow"}},
        {CharacterClass::kDwarf, {"Hammers"}},           {CharacterClass::kSorceress, {"Staff"}}, {CharacterClass::kWizard, {"Staff"}},
    };
    for (const CharacterClass klass : kCharacterClasses) {
        const std::span<const WeaponTexture> weapons = WeaponTexturesOf(klass);
        CHECK(weapons.size() == expected.at(klass).size());
        for (size_t w = 0; w < weapons.size(); ++w) {
            const CustomPart* part = WeaponPartOf(klass, w);
            CHECK(part && part->label == expected.at(klass)[w] && !part->HasPieces() &&
                  part->regions == 0);
            if (!part) continue;
            CHECK(WeaponPartOfTexture(klass, weapons[w].texture) == part);
            const SpriteImage native = *art.Preview(klass, 0);
            const SpriteImage painted = *art.CustomPreview(klass, 0, Painted(0, {std::string(part->key).c_str()}, {40, 90, 230}));
            for (uint8_t texture = 0; texture < 3; ++texture) {
                const PartEffect e = EffectOnTexture(native, painted, texture);
                // A weapon with an accent leaves its band to the accent.
                if (texture == weapons[w].texture) CHECK(e.pixels > 500 && e.moved * 100 >= e.pixels * (WeaponAccentOf(klass, w) ? 75 : 90));
                else CHECK(e.moved * 100 <= e.pixels);
            }
            // Hidden with its accent, a weapon draws nothing; the accent is a part of its own.
            CustomLook hidden = Hidden(0, {std::string(part->key).c_str()});
            if (const CustomPart* accent = WeaponAccentOf(klass, w)) hidden.SetPartHidden(accent->key, true);
            const SpriteImage gone = *art.CustomPreview(klass, 0, hidden);
            CHECK(DrawnFrom(native, weapons[w].texture) > 500 && DrawnFrom(gone, weapons[w].texture) == 0);
            CHECK(EffectOnTexture(native, gone, 0).removed * 100 <= EffectOnTexture(native, gone, 0).pixels);
        }
    }
    CHECK(WeaponAtlasName(CharacterClass::kDwarf, WeaponTexturesOf(CharacterClass::kDwarf)[0]) == "PLAYER/DWARF00_ARMS01.FTX");
    CHECK(WeaponAtlasName(CharacterClass::kFighter, WeaponTexturesOf(CharacterClass::kFighter)[1]) == "PLAYER/FIGHTER00_SHIELD01.FTX");
}

void TestPartCapabilities() {
    // EVERY SELECTABLE PART SUPPORTS HIDDEN: every Selected Part of every class takes a colour, a random colour, Reset
    // Part, Hidden and Shown. On a surface it alone covers, its colour moves every texel, Hidden clears every texel, and
    // Shown or Reset Part brings the native back.
    std::mt19937 random(3);
    for (const CharacterClass klass : kCharacterClasses) {
        for (const CustomPart& part : CustomPartsOf(klass)) {
            const std::string key(part.key);
            std::function<std::array<uint8_t, 4>(const CustomLook&)> draw;
            std::array<uint8_t, 4> native{};
            if (part.weapon >= 0) {
                // Half the texture its blue band, half plain.
                const TexelReader weapon = [](int x, int) {
                    return x < 2 ? std::array<uint8_t, 4>{40, 90, 230, 255} : std::array<uint8_t, 4>{120, 118, 100, 255};
                };
                native = weapon(part.accent ? 0 : 3, 0);
                draw = [&, weapon, native](const CustomLook& look) {
                    std::array<uint8_t, 4> texel = native;
                    WeaponShader(klass, look, size_t(part.weapon), weapon, 4, 4).Apply(texel);
                    return texel;
                };
            } else {
                uint8_t region = 1;
                while (part.regions && !(part.regions >> (region - 1) & 1)) ++region;
                const auto map = std::make_shared<RegionMap>(
                    RegionMap{4, 4, std::vector<uint8_t>(16, region), std::vector<uint16_t>(16, PieceBitOf(klass, part))});
                const TexelReader grey = [](int, int) { return std::array<uint8_t, 4>{120, 120, 120, 255}; };
                native = grey(1, 1);
                draw = [&, map, grey, native](const CustomLook& look) {
                    std::array<uint8_t, 4> texel = native;
                    LookShader(klass, look, *map, grey).ApplyAt(1, 1, texel);
                    return texel;
                };
            }
            CustomLook look{true, 0, {}};
            look.SetPartColor(key, {200, 40, 40});
            const std::array<uint8_t, 4> red = draw(look);
            const bool supports_color = red != native && red[3] == native[3];
            look.SetPartColor(key, NextRandomColor(random, look.Find(key)->color));
            const bool supports_random = draw(look) != red && draw(look)[3] == native[3];
            look.ResetPart(key);
            const bool supports_reset = look.Find(key) == nullptr && draw(look) == native;
            look.SetPartHidden(key, true);
            const bool supports_hidden = draw(look)[3] == 0;
            look.SetPartHidden(key, false);
            const bool supports_visibility = supports_hidden && draw(look) == native; // Shown gives the part back
            CHECK(supports_color && supports_random && supports_reset && supports_visibility && supports_hidden);
        }
    }
    // Saved looks stay readable: a part stored with a colour and no hidden bit is Shown, and the key of a part that no
    // longer exists (the Wizard's old Trim) changes nothing.
    CustomStore saved(fs::path("unused"));
    CustomLook stored{true, 1, {}};
    stored.SetPartColor("skin", {10, 20, 30});
    stored.SetPartHidden("trim", true);
    saved.Set({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kWizard}, stored);
    CustomStore reread(fs::path("unused"));
    CHECK(reread.Parse(saved.Serialize()));
    const std::optional<CustomLook> back = reread.Get({"CUSA10454", "SAVEDATA00", 0, 0, CharacterClass::kWizard});
    CHECK(back && back->Find("skin") && !back->Find("skin")->hidden && back->Find("trim") && back->Find("trim")->hidden);
    CHECK(FindCustomPart(CharacterClass::kWizard, "trim") == nullptr);
    const RegionMap map{4, 4, std::vector<uint8_t>(16, 4), std::vector<uint16_t>(16, 0)};
    const TexelReader grey = [](int, int) { return std::array<uint8_t, 4>{120, 120, 120, 255}; };
    std::array<uint8_t, 4> untouched = grey(1, 1);
    LookShader(CharacterClass::kWizard, Hidden(0, {"trim"}), map, grey).ApplyAt(1, 1, untouched);
    CHECK(untouched == grey(1, 1));
    // A piece part's hiding clears the texels that carry its bit and no others.
    const CustomPart* fighter_helmet = FindCustomPart(CharacterClass::kFighter, "helmet");
    CHECK(fighter_helmet != nullptr);
    if (fighter_helmet) {
        RegionMap owned = map;
        std::fill(owned.pieces.begin(), owned.pieces.end(), PieceBitOf(CharacterClass::kFighter, *fighter_helmet));
        std::array<uint8_t, 4> gone{120, 120, 120, 255};
        LookShader(CharacterClass::kFighter, Hidden(0, {"helmet"}), owned, grey).ApplyAt(2, 2, gone);
        CHECK(gone[3] == 0);
        std::array<uint8_t, 4> kept{120, 120, 120, 255};
        LookShader(CharacterClass::kFighter, Hidden(0, {"horns"}), owned, grey).ApplyAt(2, 2, kept);
        CHECK(kept[3] == 255);
        std::array<uint8_t, 4> bare{120, 120, 120, 255};
        LookShader(CharacterClass::kFighter, Hidden(0, {"helmet"}), map, grey).ApplyAt(2, 2, bare);
        CHECK(bare[3] == 255);
    }
}

void TestRandomColors() {
    // Seeded generators give the same colours; every colour is opaque RGB, bright and saturated enough to read.
    std::mt19937 a(1234), b(1234);
    std::set<std::tuple<int, int, int>> seen;
    for (int i = 0; i < 500; ++i) {
        const Rgb x = RandomVisibleColor(a), y = RandomVisibleColor(b);
        CHECK(x == y);
        const int high = std::max({x.r, x.g, x.b}), low = std::min({x.r, x.g, x.b});
        CHECK(high >= 135 && (high - low) * 100 >= high * 40);
        seen.insert({x.r, x.g, x.b});
    }
    CHECK(seen.size() > 450);
    CHECK(ColorFromHsv(0.0f, 1.0f, 1.0f) == (Rgb{255, 0, 0}) && ColorFromHsv(1.0f / 3.0f, 1.0f, 1.0f) == (Rgb{0, 255, 0}));
    // Random on one part: a new colour each time, nothing else changes.
    std::mt19937 generator(7);
    CustomLook look{true, 2, {}};
    look.SetPartHidden("hat", true);
    look.SetPartColor("dress", Rgb{10, 20, 30});
    const CustomLook before = look;
    std::optional<Rgb> previous;
    for (int i = 0; i < 20; ++i) {
        const Rgb next = NextRandomColor(generator, previous);
        CHECK(!previous || next != *previous);
        look.SetPartColor("hair", next);
        previous = next;
    }
    CHECK(look.base == 2 && look.Find("hat")->hidden && !look.Find("hat")->color && look.Find("dress")->color == (Rgb{10, 20, 30}));
    CHECK(look.Find("hair")->color == previous && !look.Find("hair")->hidden);
    CHECK(before.Find("hair") == nullptr);
    // All Colors Random: every part that takes a colour gets its own; visibility, the base and the headgear stay.
    for (const CharacterClass klass : kCharacterClasses) {
        CustomLook all{true, 3, {}};
        const std::string hidden_key(CustomPartsOf(klass).front().key);
        all.SetPartHidden(hidden_key, true);
        std::mt19937 seeded(99);
        all.RandomizeColors(klass, seeded);
        std::set<std::tuple<int, int, int>> colors;
        size_t colored = 0;
        for (const CustomPart& part : CustomPartsOf(klass)) {
            const PartLook* entry = all.Find(part.key);
            CHECK(entry && entry->color.has_value());
            if (!entry || !entry->color) continue;
            ++colored;
            colors.insert({entry->color->r, entry->color->g, entry->color->b});
            CHECK(entry->hidden == (part.key == hidden_key));
        }
        CHECK(colored >= 6 && colors.size() == colored);
        CHECK(all.base == 3 && !all.Find("headgear"));
        std::mt19937 again(99);
        CustomLook repeat{true, 3, {}};
        repeat.SetPartHidden(hidden_key, true);
        repeat.RandomizeColors(klass, again);
        CHECK(repeat == all); // deterministic with a seeded generator
        all.RandomizeColors(klass, seeded);
        for (const CustomPart& part : CustomPartsOf(klass)) {
            CHECK(all.Find(part.key)->color != repeat.Find(part.key)->color); // a new colour each time
        }
    }
}

void TestIdentityHeaderLayout() {
    // Name and details share one baseline whatever their fonts' ascents, and the line is centred in its row.
    for (const float row : {0.0f, 24.0f, 60.0f}) {
        const IdentityLine line = LayoutIdentityLine(15.0f, 19.0f, 13.0f, 18.0f, row);
        CHECK(std::abs((line.name_y + 15.0f) - (line.detail_y + 13.0f)) < 0.001f);
        CHECK(line.height == 20.0f);
        const float top = std::min(line.name_y, line.detail_y);
        if (row > line.height) CHECK(std::abs(top - (row - line.height) * 0.5f) < 0.001f);
        else CHECK(top == 0.0f);
    }
    const IdentityLine same = LayoutIdentityLine(14.0f, 18.0f, 14.0f, 18.0f, 18.0f);
    CHECK(same.name_y == same.detail_y && same.height == 18.0f);
    CHECK(PickerSwatchesHeight(20.0f, 14.0f, 4.0f) == 102.0f);
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const std::string custom = FunctionBody(page, "void EditorPage::DrawCustom(");
    const size_t swatch = custom.find("ImGui::ColorButton(\"##part_color\"");
    const size_t random = custom.find("ImGui::Button(Tr(\"Random\"))");
    const size_t reset_part = custom.find("ImGui::Button(Tr(\"Reset Part\"))");
    CHECK(swatch < random && random < reset_part && reset_part < custom.find("Tr(\"Part Visibility\")"));
    CHECK(custom.find("NextRandomColor(random_, current_color)") > random);
    CHECK(custom.find("CanColor") == std::string::npos && custom.find("CanHide") == std::string::npos);
    const size_t visibility = custom.find("PartVisibilityLabel(Tr(\"Part Visibility\"), Tr(std::string(part->label).c_str()))");
    const size_t segmented = custom.find("ui.Segmented(\"##part_visibility\", {Tr(\"Shown\"), Tr(\"Hidden\")}");
    const size_t row_end = custom.find("ui.EndRows();", reset_part);
    CHECK(visibility != std::string::npos && segmented != std::string::npos && visibility < segmented && segmented < row_end);
    const std::string row = custom.substr(reset_part, row_end - reset_part);
    CHECK(Count(row, "if (") == 1);
    CHECK(row.find("if (visibility >= 0 && (visibility == 1) != current_hidden)") != std::string::npos);
    CHECK(Count(custom, "ui.Segmented(\"##hood_style\"") == 1 && Count(custom, "ui.Segmented(\"##part_visibility\"") == 1);
    CHECK(Count(row, "ImGui::BeginDisabled(") == 0 && row.find("ImGui::EndDisabled();") < row.find("Part Visibility")); // Reset Part's alone
    for (const char* gate : {"supports_visibility", "can_hide", "hide_safe", "CanHide", "HeadgearLockedReason"}) CHECK(row.find(gate) == std::string::npos);
    CHECK(PartVisibilityLabel("Part Visibility", "Skin") == "Part Visibility (Skin)");
    CHECK(page.find("DrawHeadgearRow") == std::string::npos && page.find("##headgear") == std::string::npos);
    CHECK(ReadSource("launcher/editor_page.h").find("Headgear") == std::string::npos);
    const size_t all_random = custom.find("DrawAllColorsRandom(ui, character.klass, look);");
    const size_t reset = custom.find("DrawResetCustom(ui, look);");
    CHECK(custom.find("ui.EndRows();") < all_random && all_random < reset && reset != std::string::npos);
    const std::string all = FunctionBody(page, "void EditorPage::DrawAllColorsRandom(");
    CHECK(all.find("ui.ButtonRow(Tr(\"All Colors Random\")") != std::string::npos && all.find("look.RandomizeColors(klass, random_);") != std::string::npos);
    CHECK(all.find("SetLook(look);") != std::string::npos && all.find("look.base") == std::string::npos);
    CHECK(ReadSource("launcher/editor_page.h").find("std::mt19937 random_{std::random_device{}()};") != std::string::npos);
    const std::string picker = FunctionBody(page, "void EditorPage::DrawColorPicker(");
    CHECK(picker.find("PickerSwatchesHeight(ImGui::GetFrameHeight(), ImGui::GetTextLineHeight(), ImGui::GetStyle().ItemSpacing.y)") <
          picker.find("Tr(\"OK\")"));
    CHECK(picker.find("picker_min") == std::string::npos);
#endif
}

void TestWeaponEntries() {
    const CustomInstanceKey fighter{0, 1, CharacterClass::kFighter, 2, 0x1122334455667788ull};
    CHECK(CustomInstanceEntry(fighter) == "PLAYER/FIGHTER02_D1C02_444444CC.FTX");
    const auto same = [](const std::string& received, const std::string& expected, int line) {
        Check(received == expected, "weapon entry", line);
        if (received != expected) std::printf("  line %d: expected \"%s\", received \"%s\"\n", line, expected.c_str(), received.c_str());
    };
    // The packs of a class, in order: held, then thrown and on the ground (Fighter: sword, shield, sword, shield).
    same(CustomWeaponEntry(fighter, 0), "PLAYER/FIGHTER00_ARMS01_D1C02_444444CC.FTX", __LINE__);
    same(CustomWeaponEntry(fighter, 1), "PLAYER/FIGHTER00_SHIELD01_D1C02_444444CC.FTX", __LINE__);
    same(CustomWeaponEntry(fighter, 2), "PLAYER/FIGHTER00_ARMS01_LOST_D1C02_444444CC.FTX", __LINE__);
    same(CustomWeaponEntry(fighter, 3), "PLAYER/FIGHTER00_SHIELD01_LOST_D1C02_444444CC.FTX", __LINE__);
    same(CustomWeaponEntry(fighter, 4), "", __LINE__);
    same(CustomWeaponEntry(fighter, size_t(-1)), "", __LINE__);
    const CustomInstanceKey sorceress{3, 15, CharacterClass::kSorceress, 4, ~0ull};
    same(CustomWeaponEntry(sorceress, 0), "PLAYER/SORCERESS00_ARMS01_D4C16_00000000.FTX", __LINE__);
    same(CustomWeaponEntry(sorceress, 1), "", __LINE__);
    struct Packs {
        CharacterClass klass;
        const char* name;
        std::vector<std::pair<const char*, bool>> expected; // weapon texture, thrown
    };
    const Packs classes[] = {
        {CharacterClass::kFighter, "FIGHTER", {{"ARMS01", false}, {"SHIELD01", false}, {"ARMS01", true}, {"SHIELD01", true}}},
        {CharacterClass::kAmazon, "AMAZON", {{"ARMS01", false}, {"ARMS01", true}}},
        {CharacterClass::kDwarf, "DWARF", {{"ARMS01", false}, {"ARMS01", true}}},
        {CharacterClass::kElf, "ELF", {{"ARMS01", false}}},
        {CharacterClass::kSorceress, "SORCERESS", {{"ARMS01", false}}},
        {CharacterClass::kWizard, "WIZARD", {{"ARMS01", false}}},
    };
    for (const Packs& entry : classes) {
        const std::span<const WeaponPack> packs = WeaponPacksOf(entry.klass);
        CHECK(packs.size() == entry.expected.size());
        const CustomInstanceKey key{3, 15, entry.klass, 4, ~0ull};
        for (size_t p = 0; p < entry.expected.size() && p < packs.size(); ++p) {
            const std::string texture = std::string("PLAYER/") + entry.name + "00_" + entry.expected[p].first;
            const std::string lost = entry.expected[p].second ? "_LOST" : "";
            same(WeaponPackName(entry.klass, packs[p]), texture + lost + ".FTX", __LINE__);
            same(CustomWeaponEntry(key, p), texture + lost + "_D4C16_00000000.FTX", __LINE__);
            CHECK(CustomWeaponEntry(key, p).size() < APPEARANCE_ENTRY_BYTES);
            CHECK(WeaponPackName(entry.klass, packs[p]).size() < APPEARANCE_WEAPON_NAME_BYTES);
            CHECK(packs[p].weapon < WeaponTexturesOf(entry.klass).size() && packs[p].weapon < APPEARANCE_WEAPON_COUNT);
            CHECK(RemoteWeaponEntry(entry.klass, 0, p, 2) == texture + lost + "_NET3.FTX");
            CHECK(RemoteWeaponEntry(entry.klass, 0, p, 2).size() < APPEARANCE_ENTRY_BYTES);
        }
        same(CustomWeaponEntry(key, entry.expected.size()), "", __LINE__);
        CHECK(RemoteWeaponEntry(entry.klass, 0, entry.expected.size(), 0).empty());
        for (size_t p = 0; p < packs.size(); ++p) {
            for (size_t q = p + 1; q < packs.size(); ++q) CHECK(CustomWeaponEntry(key, p) != CustomWeaponEntry(key, q));
        }
    }
    CHECK(std::string("PLAYER/SORCERESS00_ARMS01.FTX").size() < APPEARANCE_WEAPON_NAME_BYTES);
    CustomLook look{true, 0, {}};
    CHECK(!WeaponChanged(CharacterClass::kFighter, 0, look) && !WeaponChanged(CharacterClass::kFighter, 1, look));
    look.SetPartColor("sword", Rgb{1, 2, 3});
    CHECK(WeaponChanged(CharacterClass::kFighter, 0, look) && !WeaponChanged(CharacterClass::kFighter, 1, look));
    look.SetPartHidden("shield", true);
    CHECK(WeaponChanged(CharacterClass::kFighter, 1, look));
    look.enabled = false;
    CHECK(!WeaponChanged(CharacterClass::kFighter, 0, look));
    // A weapon look changes the look's hash, so a new instance entry is made for it.
    CustomLook plain{true, 0, {}};
    plain.SetPartColor("armor", Rgb{9, 9, 9});
    CustomLook armed = plain;
    armed.SetPartColor("sword", Rgb{9, 9, 9});
    CHECK(CustomLookHash(plain) != CustomLookHash(armed));
}

void WithPartArt(const fs::path& base, const fs::path& source_dir, std::initializer_list<CharacterClass> classes,
                 const std::function<void(CharacterArt&, CpkArchive&)>& test) {
    const fs::path app0 = source_dir / "game" / "prepared" / "v1.03";
    std::error_code ec;
    if (!fs::is_regular_file(app0 / "DRACRO.CPK", ec)) {
        std::printf("installed game not present, skipping the part mapping check\n");
        return;
    }
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_US.CPK");
    sources.cache_dir = PrimedRegions(base / "part_cache", classes);
    CharacterArt art(sources);
    CpkArchive cpk;
    CHECK(cpk.Open(app0 / "DRACRO.CPK"));
    const PoseSourceScope sources_scope;
    test(art, cpk);
}

void TestCompactSummary() {
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
        const float frame = trg::layout::kControlHeight * scale;
        for (const float row : {700.0f * scale, 1000.0f * scale, 1600.0f * scale}) {
            const float control = trg::layout::ControlColumnWidth(row, scale);
            const SummaryLayout layout = LayoutCharacterSummary(row, 260.0f * scale, control, frame, 8.0f * scale, scale);
            CHECK(layout.button_height > frame);                                             // larger than a row button
            CHECK(std::abs(layout.button_y + layout.button_height * 0.5f - layout.height * 0.5f) <= 1.0f); // centred
            CHECK(std::abs(layout.button_x - (row - control)) < 0.01f && std::abs(layout.button_width - control) < 0.01f);
            CHECK(layout.button_x + layout.button_width <= row + 0.01f && layout.button_x > 260.0f * scale);
            CHECK(layout.height < 72.0f * scale); // lower than the old portrait and three text lines
        }
        // Narrow: the button never covers the identity.
        const SummaryLayout narrow = LayoutCharacterSummary(500.0f * scale, 400.0f * scale, 300.0f * scale, frame, 8.0f * scale, scale);
        CHECK(narrow.button_x >= 408.0f * scale - 0.01f && narrow.button_x + narrow.button_width <= 500.0f * scale + 0.01f);
    }
    SpriteImage image;
    image.width = 10;
    image.height = 8;
    image.rgba.assign(10 * 8 * 4, 0);
    const PixelBox empty = OpaqueBounds(image, 1);
    CHECK(empty.x0 == 0 && empty.y0 == 0 && empty.x1 == 10 && empty.y1 == 8);
    for (int y = 2; y <= 4; ++y)
        for (int x = 3; x <= 5; ++x) image.rgba[(size_t(y) * 10 + size_t(x)) * 4 + 3] = 255;
    const PixelBox box = OpaqueBounds(image, 1);
    CHECK(box.x0 == 2 && box.y0 == 1 && box.x1 == 7 && box.y1 == 6);
    const ArtFit fit = FitArt(10.0f, 20.0f, 100.0f, 200.0f, PixelBox{0, 0, 50, 50});
    CHECK(fit.scale == 2.0f && fit.x == 10.0f && fit.y == 20.0f && fit.height == 100.0f); // set against the top
    const ArtFit tall = FitArt(0.0f, 0.0f, 100.0f, 100.0f, PixelBox{5, 5, 30, 105});
    CHECK(tall.scale == 1.0f && tall.x == 37.5f && tall.width == 25.0f);
    // A pixel of the image maps back through the crop at any scale.
    const ImagePoint p = MapToImage(tall.x - 5.0f * tall.scale + 12.0f, tall.y - 5.0f * tall.scale + 40.0f, tall.x - 5.0f * tall.scale,
                                    tall.y - 5.0f * tall.scale, tall.scale);
    CHECK(p.x == 12 && p.y == 40);
#ifdef DCP_SOURCE_DIR
    const std::string page = ReadSource("launcher/editor_page.cpp");
    const std::string editor = FunctionBody(page, "void EditorPage::DrawCharacterEditor(");
    CHECK(editor.find("LayoutCharacterSummary(row_width") != std::string::npos);
    CHECK(editor.find("trg::layout::ControlColumnWidth(row_width, scale)") != std::string::npos);
    CHECK(editor.find("IconButton(Tr(\"Edit Appearance\"), [this](int pixels) { return ButtonIconTexture(ButtonIcon::kAppearance, pixels); }, ImVec2(buttons.width, layout.button_height))") != std::string::npos);
    CHECK(editor.find("ImGui::SameLine(row_start + layout.button_x)") < editor.find("Tr(\"Edit Appearance\")"));
    CHECK(editor.find("DrawIdentity(ui, ") != std::string::npos && editor.find("Tr(\"Lv\")") != std::string::npos);
    CHECK(editor.find("72.0f") == std::string::npos && editor.find("class_text") == std::string::npos);
    const std::string identity = FunctionBody(page, "void EditorPage::DrawIdentity(");
    CHECK(identity.find("ImVec2(at.x, at.y + line.name_y)") < identity.find("draw->AddText(ImVec2(x, y)"));
    CHECK(identity.find("part.changed ? ImGui::GetColorU32(ui.theme().accent)") != std::string::npos);
    const std::string view = FunctionBody(page, "void EditorPage::DrawAppearance(");
    CHECK(view.find("PreviewCrop(character.klass, color)") != std::string::npos && view.find("FitArt(") != std::string::npos);
    CHECK(view.find("InvisibleButton(\"##figure\", ImVec2(avail.x, figure_height))") != std::string::npos);
    CHECK(view.find("fit.x - float(crop->x0) * fit.scale") != std::string::npos); // hit testing follows the crop
    CHECK(view.find("DrawIdentity(ui, ImGui::GetCursorScreenPos(), identity, integrity)") < view.find("DrawCustom(ui, character, look);"));
    CHECK(view.find("TitleWithButton(ui, Tr(\"Appearance\"), Tr(\"Back to Character Editor\"), ButtonIcon::kBack)") < view.find("BeginTable("));
    CHECK(Count(view, "DrawSafeNote(") == 1 &&
          view.find("DrawSafeNote(ui, \"Appearance changes do not affect Leaderboard eligibility.\")") != std::string::npos);
    const std::string portuguese = ReadSource("launcher/localization/pt_br_ui_text.cpp");
    for (const char* text : {"\nTattoo\tTatuagem\n", "\nBodice\t", "\nBoots\t"}) CHECK(portuguese.find(text) != std::string::npos);
    CHECK(portuguese.find("\nBack to Character Editor\tVoltar ao editor de personagem\n") != std::string::npos);
    CHECK(portuguese.find("\nBack to Character\t") == std::string::npos);
#endif
}

// ---- Custom looks composed with the port's translation on one DRACRO.CPK ----

using FileList = std::vector<std::pair<std::string, std::vector<uint8_t>>>;

std::vector<uint8_t> Pattern(size_t size, uint8_t seed) {
    std::vector<uint8_t> bytes(size);
    for (size_t i = 0; i < size; ++i) bytes[i] = uint8_t(seed + i * 7);
    return bytes;
}

struct SyntheticArchive {
    fs::path path;
    uint64_t length = 0;
    FileList files;
};

SyntheticArchive MakeSyntheticArchive(const fs::path& dir) {
    SyntheticArchive archive;
    fs::create_directories(dir);
    archive.path = dir / "DRACRO.CPK";
    archive.files = {{"msgsheet/Menu.fms", Pattern(300, 1)},
                     {"PLAYER/AMAZON03.FTX", Pattern(5000, 2)},
                     {"PLAYER/FIGHTER00.MBS", Pattern(1500, 3)},
                     {"stage/Interface00.ftx", Pattern(2600, 4)},
                     {"stage/Opening.ftx", Pattern(900, 5)}};
    std::vector<std::pair<std::string, std::string>> text;
    for (const auto& [path, data] : archive.files) text.emplace_back(path, std::string(data.begin(), data.end()));
    const std::string blob = cpk_build::BuildCpkWith(text);
    WriteBytes(archive.path, std::vector<uint8_t>(blob.begin(), blob.end()));
    archive.length = blob.size();
    return archive;
}

FileList TranslatedFiles() {
    return {{"msgsheet/Menu.fms", Pattern(420, 11)}, {"stage/Interface00.ftx", Pattern(3100, 12)}};
}
FileList LookReplaced() {
    return {{"PLAYER/FIGHTER00.MBS", Pattern(1700, 21)}};
}
FileList LookAdded() {
    return {{"PLAYER/AMAZON03_X1.FTX", Pattern(6000, 22)}, {"PLAYER/AMAZON03_X2.FTX", Pattern(6001, 23)}};
}
const std::vector<std::pair<std::string, uint64_t>>& LookReserved() {
    static const std::vector<std::pair<std::string, uint64_t>> reserved = {{"PLAYER/AMAZON03_NET0.FTX", 6000},
                                                                           {"PLAYER/AMAZON03_NET1.FTX", 6000}};
    return reserved;
}

struct Composed {
    std::optional<ArchiveOverlay> translation, layer;
    ArchiveOverlay overlay; // what the guest reads
    std::string error;
};

Composed ComposeSynthetic(const SyntheticArchive& archive, const FileList& translated, bool custom, const FileList& replaced,
                          const FileList& added, const std::vector<std::pair<std::string, uint64_t>>& reserved) {
    Composed result;
    if (!translated.empty()) {
        CpkArchive cpk;
        if (cpk.Open(archive.path)) result.translation = OverlayEntries(cpk, archive.length, translated, &result.error);
    }
    if (custom) {
        result.layer = OverlayChangedEntries(archive.path, archive.length, replaced, added, &result.error, reserved,
                                             result.translation ? &*result.translation : nullptr);
    }
    if (!result.error.empty()) std::printf("overlay error: %s\n", result.error.c_str());
    if (result.translation && result.layer) result.overlay = ComposeOverlays(*result.translation, *result.layer);
    else if (result.layer) result.overlay = *result.layer;
    else if (result.translation) result.overlay = *result.translation;
    return result;
}

std::optional<std::vector<uint8_t>> EntryBytes(const SyntheticArchive& archive, const ArchiveOverlay& overlay, const std::string& path) {
    CpkArchive served;
    if (!OpenOverlaid(archive.path, overlay, served)) return std::nullopt;
    const CpkEntry* entry = served.Find(path);
    if (!entry) return std::nullopt;
    return ReadOverlaid(archive.path, overlay, entry->offset, entry->size);
}

bool Serves(const SyntheticArchive& archive, const ArchiveOverlay& overlay, const FileList& files) {
    for (const auto& [path, data] : files) {
        const auto bytes = EntryBytes(archive, overlay, path);
        if (!bytes || *bytes != data) return false;
    }
    return true;
}

// Entries nobody changed keep their place, size and id, so the native look is read exactly as before.
bool KeepsNative(const SyntheticArchive& archive, const ArchiveOverlay& overlay, const std::set<std::string>& changed) {
    CpkArchive original, served;
    if (!original.Open(archive.path) || !OpenOverlaid(archive.path, overlay, served)) return false;
    for (const CpkEntry& entry : original.entries()) {
        if (changed.count(entry.path)) continue;
        const CpkEntry* now = served.Find(entry.path);
        if (!now || now->offset != entry.offset || now->size != entry.size) return false;
    }
    return true;
}

bool NoDuplicateEntries(const ArchiveOverlay& overlay, const SyntheticArchive& archive, size_t expected) {
    CpkArchive served;
    if (!OpenOverlaid(archive.path, overlay, served) || served.entries().size() != expected) return false;
    std::set<std::string> names;
    std::set<uint32_t> ids;
    for (const CpkEntry& entry : served.entries()) {
        std::string upper = entry.path;
        for (char& c : upper) c = char(std::toupper(static_cast<unsigned char>(c)));
        if (!names.insert(upper).second || !ids.insert(entry.id).second) return false;
    }
    return true;
}

bool PatchesEqual(const ArchiveOverlay& a, const ArchiveOverlay& b) {
    return a.length == b.length && a.patches == b.patches;
}

// The appended ranges of the look layer start after every translated byte, aligned, and meet nothing of the translation.
bool AppendedAfterTranslation(const SyntheticArchive& archive, const Composed& built, uint64_t align) {
    if (!built.translation || !built.layer) return false;
    const uint64_t floor = built.translation->length;
    if (!LayerProblem(*built.layer, floor).empty()) return false;
    CpkArchive served;
    if (!OpenOverlaid(archive.path, built.overlay, served)) return false;
    for (const auto& [path, size] : LookReserved()) {
        const CpkEntry* entry = served.Find(path);
        if (!entry || entry->offset < floor || entry->offset % align != 0 || entry->size != size) return false;
        const auto at = std::find_if(built.layer->reserved.begin(), built.layer->reserved.end(),
                                     [&](const ReservedEntry& r) { return r.path == path; });
        if (at == built.layer->reserved.end() || at->offset != entry->offset) return false;
    }
    for (const auto& [path, data] : LookAdded()) {
        const CpkEntry* entry = served.Find(path);
        if (!entry || entry->offset < floor || entry->offset % align != 0) return false;
    }
    for (const auto& [at, data] : built.layer->patches) {
        if (at != 16 && at % align != 0) return false;
        for (const auto& [other, bytes] : built.translation->patches) {
            if (other == 16) continue;
            if (at < other + bytes.size() && other < at + data.size()) return false;
        }
    }
    return built.layer->length >= floor;
}

void TestCompositionAppearanceOnly(const fs::path& dir) {
    const SyntheticArchive archive = MakeSyntheticArchive(dir / "only_look");
    const Composed built = ComposeSynthetic(archive, {}, true, LookReplaced(), LookAdded(), LookReserved());
    CHECK(built.layer && !built.translation);
    if (!built.layer) return;
    for (const auto& [offset, data] : built.layer->patches) CHECK(offset == 16 || offset >= archive.length);
    CHECK(built.layer->length > archive.length);
    CHECK(Serves(archive, built.overlay, LookReplaced()) && Serves(archive, built.overlay, LookAdded()));
    CHECK(KeepsNative(archive, built.overlay, {"PLAYER/FIGHTER00.MBS"}));
    CHECK(NoDuplicateEntries(built.overlay, archive, archive.files.size() + LookAdded().size() + LookReserved().size()));
    const Composed again = ComposeSynthetic(archive, {}, true, LookReplaced(), LookAdded(), LookReserved());
    CHECK(again.layer && PatchesEqual(*again.layer, *built.layer));
}

void TestCompositionTranslationOnly(const fs::path& dir) {
    const SyntheticArchive archive = MakeSyntheticArchive(dir / "only_translation");
    const Composed built = ComposeSynthetic(archive, TranslatedFiles(), false, {}, {}, {});
    CHECK(built.translation && !built.layer);
    if (!built.translation) return;
    CHECK(Serves(archive, built.overlay, TranslatedFiles()));
    CHECK(KeepsNative(archive, built.overlay, {"msgsheet/Menu.fms", "stage/Interface00.ftx"}));
    CHECK(NoDuplicateEntries(built.overlay, archive, archive.files.size()));
}

void TestCompositionBothLayers(const fs::path& dir) {
    const SyntheticArchive archive = MakeSyntheticArchive(dir / "both");
    const Composed built = ComposeSynthetic(archive, TranslatedFiles(), true, LookReplaced(), LookAdded(), LookReserved());
    CHECK(built.translation && built.layer);
    if (!built.translation || !built.layer) return;
    CHECK(Serves(archive, built.overlay, TranslatedFiles()));
    CHECK(Serves(archive, built.overlay, LookReplaced()) && Serves(archive, built.overlay, LookAdded()));
    CHECK(AppendedAfterTranslation(archive, built, 0x800));
    CHECK(built.overlay.length == built.layer->length && built.overlay.length > built.translation->length);
    CHECK(KeepsNative(archive, built.overlay, {"msgsheet/Menu.fms", "stage/Interface00.ftx", "PLAYER/FIGHTER00.MBS"}));
    CHECK(NoDuplicateEntries(built.overlay, archive, archive.files.size() + LookAdded().size() + LookReserved().size()));

    const Composed again = ComposeSynthetic(archive, TranslatedFiles(), true, LookReplaced(), LookAdded(), LookReserved());
    CHECK(again.layer && again.translation && PatchesEqual(again.overlay, built.overlay));

    // Layering the same look again is refused, not grown.
    std::string error;
    CHECK(!OverlayChangedEntries(archive.path, archive.length, {}, LookAdded(), &error, {}, &built.overlay) && !error.empty());

    // The translation alone, with no look, is the registered overlay: nothing to add is an error, not a rewrite.
    CHECK(!OverlayChangedEntries(archive.path, archive.length, {}, {}, &error, {}, &*built.translation));
}

// Both change one entry: the look's version is served, deterministically, and the translation's other entries survive.
void TestCompositionSameEntry(const fs::path& dir) {
    const SyntheticArchive archive = MakeSyntheticArchive(dir / "same_entry");
    FileList translated = TranslatedFiles();
    translated.emplace_back("PLAYER/FIGHTER00.MBS", Pattern(1600, 31));
    std::sort(translated.begin(), translated.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const Composed built = ComposeSynthetic(archive, translated, true, LookReplaced(), LookAdded(), LookReserved());
    CHECK(built.translation && built.layer);
    if (!built.translation || !built.layer) return;
    const auto fighter = EntryBytes(archive, built.overlay, "PLAYER/FIGHTER00.MBS");
    CHECK(fighter && *fighter == LookReplaced()[0].second);
    FileList others = translated;
    others.erase(std::remove_if(others.begin(), others.end(), [](const auto& f) { return f.first == "PLAYER/FIGHTER00.MBS"; }), others.end());
    CHECK(Serves(archive, built.overlay, others));
    CHECK(Serves(archive, *built.translation, translated)); // the translation-only archive is untouched
    const Composed again = ComposeSynthetic(archive, translated, true, LookReplaced(), LookAdded(), LookReserved());
    CHECK(again.layer && PatchesEqual(again.overlay, built.overlay));
}

// A look that cannot be composed leaves the translation-only archive valid and reports no layer.
void TestCompositionFailure(const fs::path& dir) {
    const SyntheticArchive archive = MakeSyntheticArchive(dir / "failure");
    Composed base = ComposeSynthetic(archive, TranslatedFiles(), false, {}, {}, {});
    CHECK(base.translation.has_value());
    if (!base.translation) return;
    const FileList duplicate = {{"PLAYER/AMAZON03.FTX", Pattern(10, 1)}};
    std::string error;
    CHECK(!OverlayChangedEntries(archive.path, archive.length, {}, duplicate, &error, {}, &*base.translation) && !error.empty());
    const std::vector<std::pair<std::string, uint64_t>> taken = {{"stage/Opening.ftx", 100}};
    CHECK(!OverlayChangedEntries(archive.path, archive.length, {}, {}, &error, taken, &*base.translation) && !error.empty());
    const FileList missing = {{"PLAYER/NOWHERE.MBS", Pattern(10, 1)}};
    CHECK(!OverlayChangedEntries(archive.path, archive.length, missing, {}, &error, {}, &*base.translation) && !error.empty());
    CHECK(Serves(archive, *base.translation, TranslatedFiles()));
    CHECK(NoDuplicateEntries(*base.translation, archive, archive.files.size()));
    ArchiveOverlay broken = *base.translation;
    broken.length += 0x800;
    ArchiveOverlay layer = broken;
    layer.patches = {{broken.length - 0x1000, std::vector<uint8_t>(16, 1)}};
    CHECK(!LayerProblem(layer, broken.length).empty());
}

// The loader composes on the registered overlay and never reports a look that was not composed.
void TestCompositionLoader(const fs::path& source_dir) {
    (void)source_dir;
    const std::string loader = ReadSource("src/loader.c");
    CHECK(loader.find("registered_patches(\"DRACRO.CPK\"") != std::string::npos);
    CHECK(loader.find("base_length ? extend_archive(archive,length,patches,count) : overlay_archive(archive,length,patches,count)") != std::string::npos);
    CHECK(loader.find("already overlaid by a translation") == std::string::npos);
    const size_t composed = loader.find("custom looks not used, %s could not be overlaid");
    const size_t enabled = loader.find("appearance_session_enable(");
    CHECK(composed != std::string::npos && enabled != std::string::npos && composed < enabled);
}

// What one language of a build does to DRACRO.CPK, from the production profile.
bool TranslationTouchesSharedArchive(const GameBuild& build, const TextLanguage& language) {
    if (language.translation.empty()) return false;
    const TranslationProfile& profile = *build.translation;
    const std::string_view shared = "DRACRO.CPK";
    return shared == profile.archive || (language.translation == "pt-BR" && shared == profile.visual_archive);
}

// The reserved textures of a look (2 GB of archive space) are registered with one shared buffer of zeros: they stay
// reserved here, so nothing is copied for them. No registered range may overlap another.
ArchiveOverlay OverlayOfRegistered(uint64_t length, const DcpFilePatch* patches, size_t count) {
    ArchiveOverlay overlay;
    overlay.length = length;
    std::map<const uint8_t*, size_t> uses;
    std::vector<std::pair<uint64_t, uint64_t>> ranges;
    for (size_t i = 0; i < count; ++i) {
        ++uses[patches[i].data];
        ranges.emplace_back(patches[i].offset, patches[i].offset + patches[i].size);
    }
    for (size_t i = 0; i < count; ++i) {
        if (uses[patches[i].data] > 1) overlay.reserved.push_back({"reserved", patches[i].offset, patches[i].size});
        else overlay.patches.emplace_back(patches[i].offset, std::vector<uint8_t>(patches[i].data, patches[i].data + patches[i].size));
    }
    std::sort(ranges.begin(), ranges.end());
    bool disjoint = true;
    for (size_t i = 1; i < ranges.size(); ++i) disjoint &= ranges[i - 1].second <= ranges[i].first;
    CHECK(disjoint);
    return overlay;
}

// The production entry points on the build's real archive: the translation the loader registers, then the look built on it.
bool g_synthetic_only = false;

std::string RealCombination(const fs::path& base, const fs::path& source_dir, const GameBuild& build, const TextLanguage& language,
                            bool touches) {
    if (g_synthetic_only) return "NO_DATA";
    const fs::path app0 = source_dir / "game" / "prepared" / build.folder;
    const fs::path image = source_dir / "build" / "image" / build.folder;
    const fs::path archive_path = app0 / "DRACRO.CPK";
    if (!fs::is_regular_file(archive_path) || !fs::is_regular_file(image / "image.json")) return "NO_DATA";
    const int failures_before = g_failures;
    const fs::path root = base / "real_composition" / (std::string(build.folder) + "_" + std::string(language.key));
    fs::remove_all(root);
    fs::create_directories(root);
    const fs::path ini = root / "dcp.ini";
    std::ofstream(ini) << "text_language=" << language.key << "\n";

    uint64_t length = 0;
    DcpFilePatch* patches = nullptr;
    size_t count = 0;
    char text[1024];
    const char* translated = dcp_text_translation(ini.string().c_str(), image.string().c_str(), app0.string().c_str(), &length, &patches,
                                                  &count, text, sizeof(text), language.translation == kPortRussian ? 1 : 0, nullptr);
    std::optional<ArchiveOverlay> translation;
    if (translated && std::string_view(translated) == "DRACRO.CPK") {
        translation = OverlayOfRegistered(length, patches, count);
    } else {
        uint64_t stage_length = 0;
        DcpFilePatch* stage_patches = nullptr;
        size_t stage_count = 0;
        const char* stage = dcp_text_stage_overlay(&stage_length, &stage_patches, &stage_count);
        if (stage && std::string_view(stage) == "DRACRO.CPK") translation = OverlayOfRegistered(stage_length, stage_patches, stage_count);
    }
    localization::SetActiveLanguage("english");
    CHECK(translation.has_value() == touches);

    const fs::path user = root / "user";
    const fs::path learned = base / "composition_regions" / build.folder; // a player's languages share one user folder
    CopyRegionFiles(learned, EditorCacheDir(user), CharacterClass::kAmazon);
    WriteSaveFor(user, build.title_id, "SAVEDATA00", SaveWithCharacters({{1, 3}, {1, 3}}));
    CustomStore store(CustomStorePath(user));
    CustomLook blue = HairLook({30, 90, 230});
    blue.identity = IdentityFor(0, 0x1d);
    CustomLook red = HairLook({200, 0, 0});
    red.identity = IdentityFor(0, 0x1e);
    store.Set({build.title_id, "SAVEDATA00", 0, 0, CharacterClass::kAmazon}, blue);
    store.Set({build.title_id, "SAVEDATA00", 0, 1, CharacterClass::kAmazon}, red);
    CHECK(store.Save());

    struct Built {
        ArchiveOverlay layer;
        std::vector<AppearanceInstance> instances;
        std::string message;
        bool ok = false;
    };
    const auto build_look = [&](const ArchiveOverlay* under) {
        Built built;
        uint64_t look_length = 0;
        DcpFilePatch* look_patches = nullptr;
        size_t look_count = 0;
        const AppearanceInstance* instances = nullptr;
        size_t instance_count = 0;
        std::vector<DcpFilePatch> base_patches;
        if (under) {
            for (const auto& [offset, data] : under->patches) base_patches.push_back({offset, data.size(), data.data()});
        }
        char message[4096];
        const char* name = dcp_custom_appearance(image.string().c_str(), app0.string().c_str(), user.string().c_str(), 1,
                                                 under ? under->length : 0, base_patches.data(), base_patches.size(), &look_length,
                                                 &look_patches, &look_count, &instances, &instance_count, message, sizeof(message));
        built.message = message;
        built.ok = name && std::string_view(name) == "DRACRO.CPK";
        if (!built.ok) return built;
        built.layer = OverlayOfRegistered(look_length, look_patches, look_count);
        built.instances.assign(instances, instances + instance_count);
        return built;
    };
    const Built look = build_look(translation ? &*translation : nullptr);
    CHECK(look.ok && look.instances.size() == 2);
    CHECK(look.message.find("texture sets reserved for other players' looks") != std::string::npos);
    if (!look.ok) return "FAIL";
    CopyRegionFiles(EditorCacheDir(user), learned, CharacterClass::kAmazon);

    const uint64_t floor = translation ? translation->length : fs::file_size(archive_path);
    CHECK(LayerProblem(look.layer, floor).empty());
    CHECK(look.layer.length > floor);
    const ArchiveOverlay composed = translation ? ComposeOverlays(*translation, look.layer) : look.layer;

    CpkArchive original, translated_view, served;
    CHECK(original.Open(archive_path) && OpenOverlaid(archive_path, composed, served));
    if (translation) CHECK(OpenOverlaid(archive_path, *translation, translated_view));
    const CpkArchive& before = translation ? translated_view : original;
    CHECK(served.entries().size() > before.entries().size());
    size_t translated_entries = 0;
    for (const CpkEntry& entry : original.entries()) {
        const CpkEntry* kept = before.Find(entry.path);
        if (!translation || !kept || kept->offset == entry.offset) continue;
        const CpkEntry* now = served.Find(entry.path);
        const bool replaced_by_look = look.message.find(entry.path + " is also changed") != std::string::npos;
        if (!now) { CHECK(false); continue; }
        ++translated_entries;
        if (!replaced_by_look) {
            CHECK(now->size == kept->size && ReadOverlaid(archive_path, composed, now->offset, now->size) ==
                                                 ReadOverlaid(archive_path, *translation, kept->offset, kept->size));
        }
    }
    CHECK(!translation || translated_entries > 0);
    for (const AppearanceInstance& instance : look.instances) {
        const CpkEntry* entry = served.Find(instance.entry);
        CHECK(entry && entry->offset >= floor && entry->offset % served.align() == 0);
        CHECK(instance.recipe_size > 0);
    }

    // The same looks on the untranslated archive: identical recipes and identical textures (once per build).
    static std::set<std::string> compared;
    const bool compare_plain = translation && compared.insert(build.folder).second;
    const Built plain = compare_plain ? build_look(nullptr) : Built{};
    CHECK(!compare_plain || (plain.ok && plain.instances.size() == look.instances.size()));
    if (compare_plain && plain.ok && plain.instances.size() == look.instances.size()) {
        CpkArchive plain_served;
        CHECK(OpenOverlaid(archive_path, plain.layer, plain_served));
        for (size_t i = 0; i < look.instances.size(); ++i) {
            CHECK(look.instances[i].recipe_size == plain.instances[i].recipe_size &&
                  std::memcmp(look.instances[i].recipe, plain.instances[i].recipe, look.instances[i].recipe_size) == 0);
            const CpkEntry* a = served.Find(look.instances[i].entry);
            const CpkEntry* b = plain_served.Find(plain.instances[i].entry);
            CHECK(a && b && a->size == b->size);
            if (a && b && a->size == b->size) {
                CHECK(ReadOverlaid(archive_path, composed, a->offset, a->size) == ReadOverlaid(archive_path, plain.layer, b->offset, b->size));
            }
        }
    }
    return g_failures == failures_before ? "PASS" : "FAIL";
}

// One row per language of a supported build: the combination is composed on a synthetic archive, and on the real one when
// the game is installed here. EditorGroups makes one unit per supported build, so an omitted build cannot pass unnoticed.
void TestCompositionMatrix(const fs::path& base, const fs::path& source_dir, const GameBuild& build) {
    const SyntheticArchive archive = MakeSyntheticArchive(base / "matrix");
    size_t rows = 0;
    {
        bool baseline = false;
        for (const TextLanguage& language : TextLanguagesOf(&build)) {
            const bool touches = TranslationTouchesSharedArchive(build, language);
            const int before = g_failures;
            const Composed built = ComposeSynthetic(archive, touches ? TranslatedFiles() : FileList{}, true, LookReplaced(), LookAdded(), LookReserved());
            CHECK(built.layer.has_value() && built.translation.has_value() == touches);
            CHECK(Serves(archive, built.overlay, LookAdded()) && Serves(archive, built.overlay, LookReplaced()));
            if (touches) {
                CHECK(Serves(archive, built.overlay, TranslatedFiles()));
                CHECK(AppendedAfterTranslation(archive, built, 0x800));
            }
            const bool run_real = touches || !baseline;
            baseline = baseline || !touches;
            const std::string real = run_real ? RealCombination(base, source_dir, build, language, touches) : "NO_DATA";
            const bool passed = g_failures == before && real != "FAIL";
            std::printf("APPEARANCE_TRANSLATION|%s|%s|%s|%s|%s|%s\n", build.title_id, build.version, std::string(language.name).c_str(),
                        touches ? "translation+appearance" : "appearance only", real == "PASS" ? "real+synthetic" : "synthetic",
                        passed ? "PASS" : "FAIL");
            ++rows;
        }
    }
    CHECK(rows >= 1);
}

void TestCompositionRules(const fs::path& base, const fs::path& source_dir) {
    const fs::path dir = base / "composition";
    TestCompositionAppearanceOnly(dir);
    TestCompositionTranslationOnly(dir);
    TestCompositionBothLayers(dir);
    TestCompositionSameEntry(dir);
    TestCompositionFailure(dir);
    TestCompositionLoader(source_dir);
}

// One row per supported build: the Editor finds, parses and attributes a save under the build's title id.
// The save checksum is the standard CRC-32 of everything after the first four bytes, whatever the implementation: bit by bit
// is the definition every result is compared with.
uint32_t ReferenceSaveCrc32(std::span<const uint8_t> bytes) {
    if (bytes.size() <= 4) return 0;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 4; i < bytes.size(); ++i) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
}

std::vector<uint8_t> PseudoRandomBytes(size_t size, uint32_t seed) {
    std::vector<uint8_t> out(size);
    uint32_t state = seed ? seed : 1;
    for (uint8_t& byte : out) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        byte = uint8_t(state >> 11);
    }
    return out;
}

void TestSaveCrcEquivalence(const fs::path& base, const fs::path& source) {
    const std::vector<uint8_t> noise = PseudoRandomBytes(kSaveFileSize + 64, 0x9E3779B9u);
    const std::string check = std::string(4, '\0') + "123456789";
    const std::span<const uint8_t> vector(reinterpret_cast<const uint8_t*>(check.data()), check.size());
    CHECK(SaveCrc32(vector) == 0xCBF43926u && ReferenceSaveCrc32(vector) == 0xCBF43926u);

    CHECK(SaveCrc32({}) == 0);
    for (size_t size = 0; size <= 4; ++size) CHECK(SaveCrc32(std::span<const uint8_t>(noise.data(), size)) == 0);
    CHECK(SaveCrc32(std::span<const uint8_t>(noise.data(), 5)) == ReferenceSaveCrc32(std::span<const uint8_t>(noise.data(), 5)));

    // Every size around the optimized implementation's block boundaries (8, 16, 64 bytes after the skipped four) and the
    // page-sized ones.
    for (size_t size = 0; size <= 300; ++size)
        CHECK(SaveCrc32(std::span<const uint8_t>(noise.data(), size)) == ReferenceSaveCrc32(std::span<const uint8_t>(noise.data(), size)));
    for (const size_t block : {size_t(512), size_t(4096), size_t(65536)})
        for (const size_t delta : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(7), size_t(8), size_t(9)}) {
            for (const size_t size : {4 + block - delta, 4 + block, 4 + block + delta}) {
                const std::span<const uint8_t> part(noise.data(), size);
                CHECK(SaveCrc32(part) == ReferenceSaveCrc32(part));
            }
        }

    // Buffers that do not start on an aligned address.
    for (size_t offset = 0; offset < 16; ++offset)
        for (const size_t size : {size_t(5), size_t(12), size_t(13), size_t(100), size_t(4099), size_t(70001)}) {
            const std::span<const uint8_t> part(noise.data() + offset, size);
            CHECK(SaveCrc32(part) == ReferenceSaveCrc32(part));
        }

    // A whole save of pseudo-random bytes, then each kind of single change.
    const std::vector<uint8_t> full(noise.begin(), noise.begin() + std::ptrdiff_t(kSaveFileSize));
    const uint32_t full_crc = ReferenceSaveCrc32(full);
    CHECK(SaveCrc32(full) == full_crc);
    for (const size_t at : {size_t(0), size_t(3)}) {
        std::vector<uint8_t> changed = full;
        changed[at] ^= 0xFF;
        CHECK(SaveCrc32(changed) == full_crc);
    }
    for (const size_t at : {size_t(4), size_t(5), size_t(11), size_t(12), size_t(1000003), kSaveFileSize / 2, kSaveFileSize - 9, kSaveFileSize - 1}) {
        std::vector<uint8_t> changed = full;
        changed[at] ^= 0x01;
        const uint32_t crc = SaveCrc32(changed);
        CHECK(crc != full_crc && crc == ReferenceSaveCrc32(changed));
    }

    // A save written and read back through the files the launcher uses.
    const fs::path folder = base / "save_crc";
    std::error_code ec;
    fs::remove_all(folder, ec);
    std::vector<uint8_t> file = PseudoRandomBytes(kSaveFileSize, 0xC0FFEEu);
    PutU32(file, 0, 0);
    PutU32(file, 0, SaveCrc32(file));
    CHECK(ReadU32At(file, 0) == ReferenceSaveCrc32(file));
    WriteBytes(folder / "SAVEDATA00.bin", file);
    std::vector<uint8_t> read;
    CHECK(ReadBytes(folder / "SAVEDATA00.bin", read) && read == file);
    CHECK(SaveCrc32(read) == ReadU32At(read, 0));
    read[kSaveFileSize / 3] ^= 0x10;
    CHECK(SaveCrc32(read) != ReadU32At(read, 0) && SaveCrc32(read) == ReferenceSaveCrc32(read));

    // The save of every supported build, synthetic and, when present, the player's own.
    for (const GameBuild& build : SupportedBuilds()) {
        const fs::path user = folder / build.folder;
        WriteSaveFor(user, build.title_id, "SAVEDATA00", SaveWithCharacters({{1, 3}, {0, 2}}));
        const std::vector<DiscoveredSave> saves = DiscoverSaves(user, build.title_id);
        CHECK(saves.size() == 1);
        for (const DiscoveredSave& save : saves) {
            CHECK(save.model.crc_valid() && SaveCrc32(save.model.bytes()) == ReferenceSaveCrc32(save.model.bytes()));
            CHECK(SaveCrc32(save.model.bytes()) == ReadU32At(std::vector<uint8_t>(save.model.bytes().begin(), save.model.bytes().begin() + 4), 0));
        }
        std::vector<fs::path> candidates;
        if (!source.empty()) {
            candidates.push_back(source / "user");
            for (const auto& entry : fs::directory_iterator(source / "user", ec))
                if (entry.is_directory(ec)) candidates.push_back(entry.path());
        }
        for (const fs::path& candidate : candidates)
            for (const DiscoveredSave& found : DiscoverSaves(candidate, build.title_id))
                CHECK(SaveCrc32(found.model.bytes()) == ReferenceSaveCrc32(found.model.bytes()));
    }
    fs::remove_all(folder, ec);
}

void TestSaveProfiles(const fs::path& base, const fs::path& source) {
    for (const GameBuild& build : SupportedBuilds()) {
        const int before = g_failures;
        const fs::path user = base / "save_profiles" / build.folder;
        WriteSaveFor(user, build.title_id, "SAVEDATA00", SaveWithCharacters({{1, 3}, {0, 2}}));
        const std::vector<DiscoveredSave> saves = DiscoverSaves(user, build.title_id);
        CHECK(saves.size() == 1);
        CHECK(!saves.empty() && saves[0].title_id == build.title_id && saves[0].current && saves[0].model.valid() && !saves[0].region.empty());
        bool real = false;
        std::error_code ec;
        std::vector<fs::path> candidates = {source / "user"};
        for (const auto& entry : fs::directory_iterator(source / "user", ec)) {
            if (entry.is_directory(ec)) candidates.push_back(entry.path());
        }
        for (const fs::path& candidate : candidates) {
            for (const DiscoveredSave& found : DiscoverSaves(candidate, build.title_id)) real = real || (found.title_id == build.title_id && found.model.valid());
        }
        std::printf("EDITOR_SAVE|%s|%s|%s|%s\n", build.title_id, build.version, real ? "real" : "synthetic", g_failures == before ? "PASS" : "FAIL");
    }
}

// The Appearance page's colour names come out of the archive the Editor reads, in the language the launcher shows: a
// synthetic USA archive holding the project's English SystemMsg, with the Portuguese (Brazil) translation laid over it.
std::string SystemMsgSheet(const std::vector<std::string>& records) {
    std::string out("FMSB\0\0\0\0", 8);
    cpk_build::Le32(out, 0x20);
    out += std::string(8, '\0');
    cpk_build::Le32(out, uint32_t(records.size()));
    out += '\x03';
    out += std::string(7 + records.size() * 8, '\0');
    for (const std::string& record : records) out += record + '\0';
    out.resize((out.size() + 15) / 16 * 16, '\0');
    const uint32_t size = uint32_t(out.size() - 0x20);
    for (int i = 0; i < 4; ++i) out[size_t(4 + i)] = char(size >> (8 * i));
    return out + "FEOC" + std::string(12, '\0');
}

void TestPortugueseColorNames(const fs::path& base, const fs::path& source) {
    if (source.empty() || !project_sheets::Present(source, {"SystemMsg"})) {
        std::printf("localization sheets not present, skipping the Portuguese colour names\n");
        return;
    }
    const GameBuild* usa = nullptr;
    for (const GameBuild& build : SupportedBuilds()) {
        if (!usa && build.translation && build.translation->source.empty()) usa = &build;
    }
    CHECK(usa != nullptr);
    if (!usa) return;
    const project_sheets::Sheet system = project_sheets::Load(source, "SystemMsg");
    const std::string sheet = SystemMsgSheet(system.english);
    const std::string archive = cpk_build::BuildCpkWith({{"msgsheet/SystemMsg_US.fms", sheet}});
    const fs::path folder = base / "pt_colors";
    fs::create_directories(folder);
    WriteBytes(folder / "DRACRO_US.CPK", std::vector<uint8_t>(archive.begin(), archive.end()));
    CharacterArtSources sources;
    sources.archives = {folder / "DRACRO_US.CPK"};
    sources.translation = usa->translation;
    CharacterArt art(sources);
    const std::string pt(kPortPortugueseBrazil);

    const char* const dwarf[] = {"Branco Marfim", "Vermelho Carmesim", "Ébano Escuro", "Marrom Cedro", "Amarelo Âmbar"};
    const auto trimmed = [](std::string text) {
        while (!text.empty() && text.back() == ' ') text.pop_back();
        return text;
    };
    for (const CharacterClass klass : kCharacterClasses) {
        for (int color = 0; color < kNativeColorCount; ++color) {
            const size_t id = size_t(NativeColorMessage(klass, color));
            const std::string english = trimmed(system.english[id]);
            const std::string portuguese = trimmed(project_sheets::Text(system, id));
            CHECK(!english.empty() && !portuguese.empty() && english != portuguese);
            CHECK(art.ColorName(klass, color, "US") == english);                       // English stays as installed
            CHECK(art.ColorName(klass, color, "US", pt) == portuguese);               // the game's own Portuguese name
            CHECK(art.ColorName(klass, color, "US", "ko") == english);                // another port language is not laid over it
            CHECK(art.ColorName(klass, color, "US") == english);                      // and Portuguese left no state behind
            CHECK(art.ColorName(klass, color, "", pt) == portuguese);                  // the unsuffixed lookup falls back to the USA sheet
            if (klass == CharacterClass::kDwarf) CHECK(portuguese == dwarf[color]);
        }
    }
    CHECK(art.ColorName(CharacterClass::kDwarf, kNativeColorCount, "US", pt).empty() && art.ColorName(CharacterClass::kDwarf, -1, "US", pt).empty());

    // No translation profile: the sheets stay as installed whatever language is asked for.
    CharacterArtSources plain;
    plain.archives = sources.archives;
    CharacterArt untranslated(plain);
    CHECK(untranslated.ColorName(CharacterClass::kDwarf, 0, "US", pt) == "Ivory White");

    // Colour indices and the saved appearance are not part of the name: the same value picks the same preset in both languages.
    for (int color = 0; color < kNativeColorCount; ++color) {
        CHECK(NativeColorMessage(CharacterClass::kDwarf, color) == 881 + color);
        CHECK(NativeColorAtlas(CharacterClass::kDwarf, color) == "PLAYER/DWARF0" + std::to_string(color) + ".FTX");
    }
}

// The Base Color names are read through the launcher language, never the game language: on the Asia/Hong Kong build
// the Korean and Chinese slots hold text the launcher's font cannot draw.
void TestLauncherLanguageColorNames(const fs::path& source) {
    const fs::path app0 = source / "game" / "prepared" / "CUSA10209-1.00";
    const GameBuild* asia = nullptr;
    for (const GameBuild& build : SupportedBuilds()) {
        if (std::string_view(build.title_id) == "CUSA10209" && std::string_view(build.version) == "1.00") asia = &build;
    }
    std::error_code ec;
    if (source.empty() || !asia || !project_sheets::Present(source, {"SystemMsg"}) || !fs::is_regular_file(app0 / "DRACRO_CK.CPK", ec)) {
        std::printf("Asia/Hong Kong folder or localization sheets not present, skipping the launcher language colour names\n");
        return;
    }
    const project_sheets::Sheet system = project_sheets::Load(source, "SystemMsg");
    CharacterArtSources sources = ArtSourcesOf(app0, "DRACRO_CK.CPK");
    sources.translation = asia->translation;
    CharacterArt art(sources);
    const TextLanguage& english = LauncherDisplayLanguage(asia, kEnglishKey);
    const TextLanguage& portuguese = LauncherDisplayLanguage(asia, kPortugueseBrazilKey);
    const auto trimmed = [](std::string text) {
        while (!text.empty() && text.back() == ' ') text.pop_back();
        return text;
    };
    const auto ascii = [](const std::string& text) {
        return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
    };
    for (const CharacterClass klass : kCharacterClasses) {
        for (int color = 0; color < kNativeColorCount; ++color) {
            const size_t id = size_t(NativeColorMessage(klass, color));
            const std::string shown_english = art.ColorName(klass, color, std::string(english.suffix), std::string(english.translation));
            const std::string shown_portuguese = art.ColorName(klass, color, std::string(portuguese.suffix), std::string(portuguese.translation));
            CHECK(shown_english == trimmed(system.english[id]) && ascii(shown_english));
            CHECK(shown_portuguese == trimmed(project_sheets::Text(system, id)) && !shown_portuguese.empty());
            CHECK(shown_portuguese.find("\xEF\xBF\xBD") == std::string::npos);
            // The game's own Korean and Chinese names are different text, and never what the Editor shows.
            const std::string korean = art.ColorName(klass, color, "KR");
            CHECK(!korean.empty() && korean != shown_english && korean != shown_portuguese && !ascii(korean));
        }
    }
}

// A name that is not UTF-8 never reaches the Base Color list: the US sheet's name stands in, or the caller's own label.
void TestMalformedColorNames(const fs::path& base) {
    const fs::path folder = base / "malformed_colors";
    fs::create_directories(folder);
    std::vector<std::string> english(901), french(901);
    for (size_t i = 0; i < english.size(); ++i) english[i] = french[i] = "Name " + std::to_string(i);
    const size_t first = size_t(NativeColorMessage(CharacterClass::kDwarf, 0));
    french[first] = "Rouge\xFF\xFE";
    french[first + 1] = "Cuivr\xC3";
    french[first + 2] = "Ébène";
    for (const bool with_english : {true, false}) {
        std::vector<std::pair<std::string, std::string>> files = {{"msgsheet/SystemMsg_FR.fms", SystemMsgSheet(french)}};
        if (with_english) files.push_back({"msgsheet/SystemMsg_US.fms", SystemMsgSheet(english)});
        const std::string archive = cpk_build::BuildCpkWith(files);
        const fs::path path = folder / (with_english ? "with_english.cpk" : "without_english.cpk");
        WriteBytes(path, std::vector<uint8_t>(archive.begin(), archive.end()));
        CharacterArtSources sources;
        sources.archives = {path};
        CharacterArt art(sources);
        CHECK(art.ColorName(CharacterClass::kDwarf, 0, "FR") == (with_english ? english[first] : std::string()));
        CHECK(art.ColorName(CharacterClass::kDwarf, 1, "FR") == (with_english ? english[first + 1] : std::string()));
        CHECK(art.ColorName(CharacterClass::kDwarf, 2, "FR") == "Ébène" && art.ColorName(CharacterClass::kDwarf, 3, "FR") == french[first + 3]);
    }
}

// A group is a list of units. Run one after another they are the sequential suite; under DCP_TEST_JOBS each is a process.
struct EditorUnit {
    std::string name;
    int weight; // relative cost, heaviest first
    std::vector<std::string> after;
    std::function<void()> run;
};

struct EditorGroup {
    std::string name;
    bool needs_game;
    std::vector<EditorUnit> units;
};

bool GameDataPresent(const fs::path& source) {
    return !source.empty() && fs::is_regular_file(source / "game" / "prepared" / "v1.03" / "DRACRO.CPK") &&
           fs::is_regular_file(source / "build" / "image" / "v1.03" / "image.json");
}

std::string LearnUnit(CharacterClass klass) { return "editor-real-art/custom-" + std::string(ClassName(klass)); }

std::vector<std::string> LearnUnits(std::initializer_list<CharacterClass> classes) {
    std::vector<std::string> ids;
    for (const CharacterClass klass : classes) ids.push_back(LearnUnit(klass));
    return ids;
}

std::vector<EditorUnit> TranslationUnits(const fs::path& base, const fs::path& source) {
    std::vector<EditorUnit> units;
    units.push_back({"rules", 2, {}, [=] { TestCompositionRules(base, source); }});
    for (const GameBuild& build : SupportedBuilds()) {
        const bool real = fs::is_regular_file(source / "game" / "prepared" / build.folder / "DRACRO.CPK");
        units.push_back({std::string(build.title_id) + "-" + build.version, real ? 20 : 2, {}, [=, &build] { TestCompositionMatrix(base, source, build); }});
    }
    return units;
}

std::vector<EditorUnit> RealArtUnits(const fs::path& base, const fs::path& source) {
    std::vector<EditorUnit> units;
    units.push_back({"presets", 10, {}, [=] { TestRealArt(source); }});
    for (const CharacterClass klass : kCharacterClasses) { // the maps every other real unit waits for
        units.push_back({"custom-" + std::string(ClassName(klass)), 1000, {}, [=] { TestRealCustom(base, source, klass); }});
    }
    return units;
}

std::vector<EditorUnit> RealOverlayUnits(const fs::path& base, const fs::path& source) {
    using enum CharacterClass;
    std::vector<EditorUnit> units;
    units.push_back({"saved-looks", 20, LearnUnits({kAmazon, kFighter}), [=] { TestRealCustomOverlay(base, source); }});
    units.push_back({"helmet-hidden", 25, LearnUnits({kAmazon, kFighter}), [=] { TestRealHelmetHiddenOverlay(base, source); }});
    units.push_back({"remote-parity", 25, LearnUnits({kFighter, kElf}), [=] { TestRemoteLookParity(base, source); }});
    for (const CharacterClass klass : kCharacterClasses) {
        units.push_back({"base-" + std::string(ClassName(klass)), 30, {LearnUnit(klass)}, [=] { TestCustomBaseInvariant(base, source, klass); }});
    }
    return units;
}

std::vector<EditorUnit> RealPartsUnits(const fs::path& base, const fs::path& source) {
    using enum CharacterClass;
    std::vector<EditorUnit> units;
    units.push_back({"feather", 5, {LearnUnit(kAmazon)}, [=] { TestFeather(base, source); }});
    units.push_back({"no-headgear", 1, {}, [=] { TestNoHeadgear(base, source); }});
    units.push_back({"horns-coverage", 1, {}, [=] { TestFighterHornCoverage(source); }});
    const std::vector<LocalBuild> builds = FighterHornBuilds(source);
    for (size_t i = 0; i < builds.size(); ++i) {
        std::string name = "horns-" + std::string(builds[i].name);
        std::replace_if(name.begin(), name.end(), [](char c) { return c == ' ' || c == '/'; }, '-');
        units.push_back({name, builds[i].Present() ? 25 : 1, {}, [=] { TestFighterHornBuild(base, source, i); }});
    }
    units.push_back({"preparation", 15, {}, [=] { TestAppearancePrepare(base, source); }});
    const auto add = [&](const char* name, int weight, CharacterClass klass, void (*test)(CharacterArt&, CpkArchive&)) {
        units.push_back({name, weight, {LearnUnit(klass)}, [=] { WithPartArt(base, source, {klass}, test); }});
    };
    add("amazon", 30, kAmazon, TestAmazonParts);
    add("sorceress", 12, kSorceress, TestSorceressParts);
    add("sorceress-split", 8, kSorceress, TestSorceressSplit);
    add("fighter", 50, kFighter, TestFighterParts);
    add("fighter-helmet-horns", 25, kFighter, TestFighterHelmetAndHorns);
    add("fighter-bare-head", 33, kFighter, TestFighterBareHead);
    add("fighter-contexts", 63, kFighter, TestFighterHelmetContexts);
    add("dwarf", 80, kDwarf, TestDwarfParts);
    add("dwarf-head", 16, kDwarf, TestDwarfHeadAndGear);
    add("elf", 40, kElf, TestElfParts);
    for (const CharacterClass klass : kCharacterClasses) {
        units.push_back({"hides-" + std::string(ClassName(klass)), 40, {LearnUnit(klass)},
                         [=] { WithPartArt(base, source, {klass}, [=](CharacterArt& art, CpkArchive& cpk) { TestEveryPartHides(art, cpk, klass); }); }});
    }
    units.push_back({"weapons", 10, LearnUnits({kFighter, kAmazon, kElf, kDwarf, kSorceress, kWizard}), [=] {
                         WithPartArt(base, source, {kFighter, kAmazon, kElf, kDwarf, kSorceress, kWizard},
                                     [](CharacterArt& art, CpkArchive&) { TestClassWeapons(art); });
                     }});
    return units;
}

std::vector<EditorUnit> RealPoseUnits(const fs::path& base, const fs::path& source) {
    using enum CharacterClass;
    std::vector<EditorUnit> units;
    const auto add = [&](const char* name, int weight, CharacterClass klass, void (*test)(CharacterArt&, CpkArchive&)) {
        units.push_back({name, weight, {LearnUnit(klass)}, [=] { WithPartArt(base, source, {klass}, test); }});
    };
    add("sorceress", 12, kSorceress, TestSorceressPoses);
    add("amazon", 8, kAmazon, TestAmazonPoses);
    add("dwarf", 12, kDwarf, TestDwarfPoses);
    add("fighter", 25, kFighter, TestFighterPoses);
    add("elf", 8, kElf, TestElfPoses);
    add("elf-materials", 30, kElf, TestElfMaterials);
    add("wizard", 10, kWizard, TestWizardPoses);
    add("wizard-parts", 40, kWizard, TestWizardParts);
    units.push_back({"cache-version", 25, {}, [=] { TestPartCacheVersion(base, source); }});
    units.push_back({"lost-weapons", 10, LearnUnits({kFighter, kAmazon, kDwarf}),
                     [=] { WithPartArt(base, source, {kFighter, kAmazon, kDwarf}, TestLostWeapons); }});
    return units;
}

EditorGroup SingleUnit(const char* name, int weight, std::function<void()> run) { return {name, false, {{"all", weight, {}, std::move(run)}}}; }

void TestWizardHoodStyle(const fs::path& base) {
    const CustomKey wizard{"CUSA10454", "SAVEDATA00", 0, 1, CharacterClass::kWizard};
    const CustomKey other{"CUSA10454", "SAVEDATA00", 0, 2, CharacterClass::kWizard};
    const CustomKey elf{"CUSA10454", "SAVEDATA00", 0, 3, CharacterClass::kElf};
    const fs::path path = base / "wizard-hood.dat";
    CustomStore store(path);
    CustomLook look{true, 3, {}};
    CHECK(look.WizardHoodStyle() == HoodStyle::kOriginal && !look.active());
    const Rgb color{39, 106, 178};
    look.SetPartColor("hood", color);
    look.SetPartHidden("hood", true);
    store.Set(wizard, look);
    store.Set(elf, look);
    CHECK(store.Save());
    CustomStore restarted(path);
    CHECK(restarted.Load());
    CHECK(restarted.Get(wizard)->WizardHoodStyle() == HoodStyle::kHidden);
    CHECK(restarted.Get(elf)->Find("hood")->hidden);
    look = EditableLook(restarted.Get(wizard), 3);
    look.SetWizardHoodStyle(HoodStyle::kUp);
    CHECK(look.active() && look.Find("hood")->color == color && !look.Find("hood")->hidden);
    auto original = look;
    original.SetWizardHoodStyle(HoodStyle::kOriginal);
    CHECK(CustomLookHash(look) != CustomLookHash(original));
    restarted.Set(wizard, StorableLook(look));
    restarted.Set(other, StorableLook(original));
    CHECK(restarted.Save());
    CHECK(store.Load());
    CHECK(store.Get(wizard) == look && store.Get(other) == original);
    CHECK(store.Get(elf)->Find("hood")->hidden);
    std::mt19937 random(5);
    look.RandomizeColors(CharacterClass::kWizard, random);
    CHECK(look.WizardHoodStyle() == HoodStyle::kUp && look.Find("hood")->color != color);
    look.ResetPart("hood");
    CHECK(look.WizardHoodStyle() == HoodStyle::kOriginal && !look.Find("hood"));
    original.ResetOverrides();
    CHECK(original.WizardHoodStyle() == HoodStyle::kOriginal && !original.active() && original.base == 3);
    localization::SetActiveLanguage("brazilian_portuguese");
    CHECK(std::string(Tr("Hood Style")) == "Estilo do Capuz");
    localization::SetActiveLanguage("english");
}

void TestWizardHoodArt(const fs::path& source) {
    if (g_synthetic_only) return;
    const auto app0 = source / "game" / "prepared" / "v1.03";
    const auto archive_path = app0 / "DRACRO.CPK";
    if (!fs::is_regular_file(archive_path)) {
        std::puts("Wizard hood art: no local Wizard archive");
        return;
    }
    CpkArchive archive;
    CHECK(archive.Open(archive_path));
    const EntryReader read = [&](const std::string& name) {
        const auto* entry = archive.Find(name);
        return entry ? archive.Read(*entry) : std::vector<uint8_t>{};
    };
    const auto bytes = read("PLAYER/WIZARD00.MBS");
    auto damaged = bytes;
    if (damaged.empty()) return;
    damaged.back() ^= 1;
    std::string error;
    CHECK(!WizardModelWithHoods(damaged, nullptr, &error));
    const auto original = ParseMbs(bytes);
    WizardHoodCoverage coverage;
    const auto patched = WizardModelWithHoods(bytes, &coverage, &error);
    CHECK(patched && original);
    if (!patched || !original) return;
    const auto hooded = ParseMbs(*patched);
    CHECK(hooded && coverage.native_keys == 210 && coverage.generated_keys == 1190 && coverage.empty_keys == 674);
    if (!hooded) return;
    CHECK(hooded->layers.size() == original->layers.size() + coverage.generated_keys);
    CHECK(hooded->keys.size() == original->keys.size() && hooded->transforms.size() == original->transforms.size());
    CHECK(hooded->frames.size() == original->frames.size() && hooded->animations.size() == original->animations.size());
    std::set<uint16_t> art_sources;
    std::set<std::pair<float, float>> tile_origins;
    std::map<uint16_t, uint16_t> original_piece_sources;
    const auto closes_fan = [&](size_t section, uint16_t index) {
        uint32_t start = 0;
        std::memcpy(&start, patched->data() + section, sizeof(start));
        const size_t quad = size_t(start) + 48 * index;
        return quad + 48 <= patched->size() && std::memcmp(patched->data() + quad + 8, patched->data() + quad + 40, 8) == 0;
    };
    size_t tested_animations = 0;
    for (size_t a = 0; a < original->animations.size(); ++a) {
        const MbsAnimation& animation = original->animations[a];
        if (!animation.track_count) continue;
        ++tested_animations;
        CHECK(hooded->animations[a].bounds == animation.bounds);
        for (size_t t = animation.first_track; t < size_t(animation.first_track) + animation.track_count; ++t) {
            const MbsTrack& track = original->tracks[t];
            for (size_t f = track.first_frame; f < size_t(track.first_frame) + track.frame_count; ++f) {
                const MbsFrame& frame = original->frames[f];
                const MbsFrame& actual = hooded->frames[f];
                const MbsTransform& before = original->transforms[frame.transform];
                const MbsTransform& after = hooded->transforms[actual.transform];
                CHECK(actual.key == frame.key && actual.transform == frame.transform && actual.duration == frame.duration);
                CHECK(before.move == after.move && before.rotate == after.rotate && before.scale == after.scale && before.tint == after.tint);
            }
        }
    }
    for (size_t i = 0; i < original->keys.size(); ++i) {
        const MbsKey& before = original->keys[i];
        const MbsKey& after = hooded->keys[i];
        CHECK(after.bounds == before.bounds);
        const auto layers = std::span(hooded->layers).subspan(after.first_layer, after.layer_count);
        size_t current = 0;
        for (const MbsLayer& layer : layers) {
            if (layer.id == kGeneratedWizardHood) {
                art_sources.insert(layer.source);
                const MbsQuad& quad = hooded->sources[layer.source];
                CHECK(closes_fan(0xB8, layer.source) && closes_fan(0xC0, layer.destination));
                tile_origins.emplace(quad.corners[0].x, quad.corners[0].y);
                const auto native_layers = std::span(original->layers).subspan(before.first_layer, current);
                const MbsLayer* anchor = &native_layers.back();
                if (anchor->id == 566 || anchor->id == 567) {
                    const auto face = std::find_if(native_layers.begin(), native_layers.end(), [](const MbsLayer& l) { return l.id == 28; });
                    CHECK(face != native_layers.end());
                    if (face != native_layers.end()) anchor = &*face;
                }
                if (anchor->id >= 503 && anchor->id <= 509) {
                    const auto back = std::find_if(native_layers.begin(), native_layers.end(), [](const MbsLayer& l) {
                        return l.id == 3 || l.id == 207;
                    });
                    CHECK(back != native_layers.end());
                    if (back != native_layers.end()) anchor = &*back;
                }
                const bool rear_hood = quad.corners[0].x == 3300.f / kWizardAtlasSize && quad.corners[0].y == 2840.f / kWizardAtlasSize;
                CHECK(layer.texture == anchor->texture && layer.color == (rear_hood ? 0 : anchor->color) && layer.flags == anchor->flags);
                const MbsQuad& target = hooded->destinations[layer.destination];
                const MbsQuad& head = original->destinations[anchor->destination];
                CHECK(std::hypot(target.center.x - head.center.x, target.center.y - head.center.y) < 60.f);
            } else {
                const MbsLayer& old = original->layers[before.first_layer + current++];
                if (layer.source != old.source) {
                    constexpr std::array copied_ids{552u, 551u, 3u, 4u, 24u, 28u, 26u, 19u, 2u};
                    const auto index = size_t(layer.source - original->sources.size());
                    CHECK(index < copied_ids.size() && old.id == copied_ids[index]);
                    original_piece_sources.emplace(layer.source, old.source);
                }
                CHECK(layer.id == old.id && layer.flags == old.flags && layer.blend == old.blend && layer.color == old.color &&
                      layer.texture == old.texture && layer.attributes == old.attributes &&
                      layer.destination == old.destination);
            }
        }
        CHECK(current == before.layer_count);
    }
    CHECK(art_sources.size() == coverage.generated_keys && tile_origins.size() == 19 && original_piece_sources.size() == 9);
    std::printf("Wizard hood: %zu active animations, %zu native crown keys, %zu generated keys, %zu other keys\n",
                tested_animations, coverage.native_keys, coverage.generated_keys, coverage.empty_keys);
    CharacterArt art(ArtSourcesOf(app0, "DRACRO_US.CPK"));
    for (int color = 0; color < kNativeColorCount; ++color) {
        const CharacterClass wizard = CharacterClass::kWizard;
        const auto atlas = read(NativeColorAtlas(wizard, color));
        CHECK(MatchesWizardHoodAtlas(atlas, color));
        auto up = atlas;
        CHECK(WizardHoodAtlas(up, *original, HoodStyle::kUp, true, &error));
        CHECK(up.size() == atlas.size() && up != atlas);
        if (color != 0) continue;
        const auto layout = FtxLayoutOf(up, 0);
        CHECK(layout.has_value());
        if (layout) {
            // The seam of the profile uses BC7 blocks with separate skin and cloth palettes.
            size_t split_blocks = 0;
            for (int y = 3052; y < 3212; y += 4) {
                for (int x = 2184; x < 2344; x += 4)
                    split_blocks += up[FtxBlockOffset(*layout, x / 4, y / 4)] == 0x80;
            }
            CHECK(split_blocks > 0);
        }
        const auto native_surface = ReadFtxSurface(atlas, 0);
        const auto raised_surface = ReadFtxSurface(std::move(up), 0);
        CHECK(native_surface && raised_surface);
        if (!native_surface || !raised_surface) continue;
        const auto opaque = [](const FtxSurface& surface, const MbsQuad& q) {
            const int left = int(q.corners[0].x * kWizardAtlasSize);
            const int top = int(q.corners[0].y * kWizardAtlasSize);
            const int right = int(q.corners[2].x * kWizardAtlasSize);
            const int bottom = int(q.corners[2].y * kWizardAtlasSize);
            size_t count = 0;
            for (int y = top; y < bottom; y += 4)
                for (int x = left; x < right; x += 4)
                    count += surface.Texel(x, y)[3] > 127;
            return count;
        };
        for (const uint32_t piece : {256u, 258u, 259u, 263u, 269u, 516u, 518u, 530u, 531u, 534u, 537u, 546u, 557u, 558u, 561u, 562u}) {
            const auto layer = std::find_if(original->layers.begin(), original->layers.end(), [&](const MbsLayer& l) {
                return l.id == piece && l.texture == 0;
            });
            CHECK(layer != original->layers.end());
            if (layer == original->layers.end()) continue;
            const MbsQuad& quad = original->sources[layer->source];
            CHECK(opaque(*native_surface, quad) > 0 && opaque(*raised_surface, quad) == 0);
        }
        // Knockdown, both phases of the jump, teleport, and the crossbow slide body track.
        for (const auto& [pose_key, anchor] : {std::pair{352u, 14u}, {362u, 16u}, {430u, 17u}, {439u, 19u},
                                              {511u, 23u}, {525u, 23u}, {1368u, 207u}}) {
            const MbsKey& key = hooded->keys[pose_key];
            const auto layers = std::span(hooded->layers).subspan(key.first_layer, key.layer_count);
            const auto hood = std::find_if(layers.begin(), layers.end(), [](const MbsLayer& layer) { return layer.id == kGeneratedWizardHood; });
            CHECK(hood != layers.end() && hood != layers.begin() && (hood - 1)->id == anchor &&
                  opaque(*raised_surface, hooded->sources[hood->source]) > 0);
        }
        const auto hood_tile = [&](size_t key_index) -> std::optional<std::pair<float, float>> {
            const MbsKey& key = hooded->keys[key_index];
            const auto layers = std::span(hooded->layers).subspan(key.first_layer, key.layer_count);
            const auto hood = std::find_if(layers.begin(), layers.end(), [](const MbsLayer& layer) { return layer.id == kGeneratedWizardHood; });
            if (hood == layers.end()) return std::nullopt;
            const MbsPoint point = hooded->sources[hood->source].corners[0];
            return std::pair{point.x, point.y};
        };
        CHECK(hood_tile(488) && hood_tile(488) == hood_tile(500)); // Slide entry and slide in motion.
        CHECK(hood_tile(158) && hood_tile(158) == hood_tile(159) && hood_tile(159) == hood_tile(160));
        CHECK(hood_tile(492) && hood_tile(492) != hood_tile(159)); // Keep the approved slide recovery artwork.
        CHECK(hood_tile(237) && hood_tile(237) == hood_tile(249)); // Both casting directions use the reference fabric.
        CHECK(hood_tile(258) && hood_tile(258) == hood_tile(259) && hood_tile(259) == hood_tile(262));
        CHECK(hood_tile(259) != hood_tile(270)); // Use the new drawing only for the downward spell.
        CHECK(!hood_tile(1377)); // The auxiliary hair track must not draw a second hood.
        struct CastingHood {
            size_t key;
            int width;
            int height;
        };
        for (const auto& [pose_key, width, height] : {CastingHood{237, 128, 160}, {259, 204, 120},
                                                      {270, 112, 160}, {273, 128, 144}}) {
            const MbsKey& key = hooded->keys[pose_key];
            const auto layers = std::span(hooded->layers).subspan(key.first_layer, key.layer_count);
            const auto hood = std::find_if(layers.begin(), layers.end(), [](const MbsLayer& layer) { return layer.id == kGeneratedWizardHood; });
            CHECK(hood != layers.end());
            if (hood != layers.end()) {
                const auto& corners = hooded->sources[hood->source].corners;
                CHECK((corners[2].x - corners[0].x) * kWizardAtlasSize == width);
                CHECK((corners[2].y - corners[0].y) * kWizardAtlasSize == height);
            }
            const auto face = std::find_if(layers.begin(), layers.end(), [](const MbsLayer& layer) { return layer.id == 4 || layer.id == 24; });
            CHECK(face != layers.end() && face->source >= original->sources.size() &&
                  opaque(*raised_surface, hooded->sources[face->source]) == 0);
        }
        for (const size_t pose_key : {249u, 270u, 273u, 500u}) {
            const MbsKey& key = hooded->keys[pose_key];
            const auto layers = std::span(hooded->layers).subspan(key.first_layer, key.layer_count);
            const auto lining = std::find_if(layers.begin(), layers.end(), [](const MbsLayer& layer) { return layer.id == 552; });
            CHECK(lining != layers.end() && lining->source == original->sources.size() &&
                  opaque(*raised_surface, hooded->sources[lining->source]) == 0);
        }
        CHECK(opaque(*raised_surface, hooded->sources[original->sources.size() + 1]) == 0);
    }
    static constexpr CharacterClass wizard = CharacterClass::kWizard;
    const auto* preview = art.Preview(wizard, 0);
    CHECK(preview && art.WizardHoodPreviewAvailable(0));
    if (!preview) return;
    CustomLook look{true, 0, {}};
    look.SetWizardHoodStyle(HoodStyle::kUp);
    const auto* raised = art.CustomPreview(wizard, 0, look);
    CHECK(raised && raised->rgba != preview->rgba);
    if (!raised) return;
    const auto raised_rgba = raised->rgba;
    look.SetPartColor("hood", {140, 38, 66});
    const auto* recolored = art.CustomPreview(wizard, 0, look);
    CHECK(recolored && recolored->rgba != raised_rgba);
    look.SetWizardHoodStyle(HoodStyle::kHidden);
    const auto* hidden = art.CustomPreview(wizard, 0, look);
    CHECK(hidden && hidden->rgba != raised_rgba && hidden->rgba != preview->rgba);
    look.ResetOverrides();
    CHECK(art.CustomPreview(wizard, 0, look) == preview);

    std::vector<CustomInstance> instances;
    for (const HoodStyle style : {HoodStyle::kUp, HoodStyle::kHidden}) {
        CustomInstance instance{};
        instance.look = CustomLook{true, 0, {}};
        instance.look.SetWizardHoodStyle(style);
        instance.instance = {0, int(instances.size()), wizard, 0, CustomLookHash(instance.look)};
        instance.entry = CustomInstanceEntry(instance.instance);
        instance.identity[0] = uint8_t(instances.size() + 1);
        instances.push_back(std::move(instance));
    }
    std::vector<std::string> notes;
    auto png = source / "wizard-menu-hood-transparent.png";
    if (!fs::is_regular_file(png)) png.clear();
    const auto overlay = BuildCustomOverlay(archive_path, instances, art, notes, nullptr, nullptr, png);
    if (!overlay) for (const auto& note : notes) std::printf("Wizard hood: %s\n", note.c_str());
    CHECK(overlay && overlay->wizard_hoods && overlay->runtime.size() == instances.size());
    if (!overlay || !overlay->wizard_hoods || overlay->runtime.size() != instances.size()) return;
    CpkArchive served;
    CHECK(OpenOverlaid(archive_path, overlay->overlay, served, &error));
    const auto* model_entry = served.Find("PLAYER/WIZARD00.MBS");
    CHECK(model_entry && ReadOverlaid(archive_path, overlay->overlay, model_entry->offset, model_entry->size) == *patched);
    for (size_t i = 0; i < instances.size(); ++i) {
        const AppearanceInstance& row = overlay->runtime[i];
        const auto recipe = appearance_net::Decode(std::span(row.recipe, row.recipe_size));
        CHECK(recipe && LookOfRecipe(*recipe).WizardHoodStyle() == instances[i].look.WizardHoodStyle());
        CHECK(served.Find(instances[i].entry) && row.identity[0] == instances[i].identity[0]);
        CHECK(bool(row.wizard_menu_portrait) == (!png.empty() && instances[i].look.WizardHoodStyle() == HoodStyle::kUp));
    }
    if (!png.empty()) {
        const auto* portrait = served.Find(APPEARANCE_WIZARD_MENU_ENTRY);
        CHECK(portrait && served.Find("OTHER/BG_WIZARD.FTX"));
        if (portrait) {
            const auto texture = ReadFtxSurface(ReadOverlaid(archive_path, overlay->overlay, portrait->offset, portrait->size), 0);
            CHECK(texture && texture->width() == 2048 && texture->height() == 2048);
            if (texture) CHECK(texture->Texel(0, 0)[3] == 0 && texture->Texel(1520, 175)[3] > 240);
        }
    }
    const std::string base_atlas = NativeColorAtlas(wizard, 0);
    const auto* atlas_entry = served.Find(base_atlas);
    const auto before_atlas = ReadFtxSurface(read(base_atlas), 0);
    const auto after_atlas = atlas_entry ? ReadFtxSurface(ReadOverlaid(archive_path, overlay->overlay, atlas_entry->offset, atlas_entry->size), 0)
                                         : std::nullopt;
    CHECK(before_atlas && after_atlas);
    if (before_atlas && after_atlas) {
        for (const auto& [copy, source] : original_piece_sources) {
            const auto& from = original->sources[source].corners;
            const auto& to = hooded->sources[copy].corners;
            const int from_x = int(from[0].x * kWizardAtlasSize), from_y = int(from[0].y * kWizardAtlasSize);
            const int to_x = int(to[0].x * kWizardAtlasSize), to_y = int(to[0].y * kWizardAtlasSize);
            const int width = int((from[2].x - from[0].x) * kWizardAtlasSize);
            const int height = int((from[2].y - from[0].y) * kWizardAtlasSize);
            bool identical = true;
            for (int y = -4; y < height + 4 && identical; ++y) {
                for (int x = -4; x < width + 4 && identical; ++x)
                    identical = before_atlas->Texel(from_x + x, from_y + y) == after_atlas->Texel(to_x + x, to_y + y);
            }
            CHECK(width > 0 && height > 0 && identical);
        }
        for (const auto& [animation, frame] : {std::pair{1u, 0u}, {21u, 0u}, {25u, 0u}, {51u, 0u}, {52u, 0u}, {112u, 0u},
                                               {4u, 2u}, {42u, 7u}, {91u, 6u}, {93u, 4u}, {95u, 3u}, {97u, 5u}}) {
            SpriteRequest request;
            request.animation = animation;
            request.frame = frame;
            request.mbs = &*original;
            request.textures[0] = &*before_atlas;
            const SpriteImage native = RenderSprite(request);
            request.mbs = &*hooded;
            request.textures[0] = &*after_atlas;
            const SpriteImage overlaid = RenderSprite(request);
            // Equal texels can still round to an adjacent byte when filtered at a different UV origin.
            CHECK(!native.rgba.empty() && std::equal(native.rgba.begin(), native.rgba.end(), overlaid.rgba.begin(), overlaid.rgba.end(),
                  [](uint8_t a, uint8_t b) { return std::abs(int(a) - int(b)) <= 1; }));
        }
    }
}

std::vector<EditorGroup> EditorGroups(const fs::path& base, const fs::path& source) {
    return {
        SingleUnit("editor-save-crc", 2, [=] { TestSaveCrcEquivalence(base, source); }),
        SingleUnit("editor-save-parse", 6, [=] { TestCrc32(); TestParseValid(); TestInvalidCrc(); TestTruncated(); TestSlots(); TestCharacters(); TestSaveProfiles(base, source); }),
        SingleUnit("editor-save-write", 3,
         [=] {
             TestEdits();
             TestSerializeRecomputesCrc();
             TestAtomicWrite(base);
             TestBackupRestore(base);
             TestImport(base);
             TestSaveEdit(base);
             TestInvalidAppearance(base);
             TestNoChangeGuarantee();
             TestDifficultyModel();
             TestDifficultySlots();
             TestDifficultyUltimate(base);
             TestDifficultyEdit(base);
             TestDifficultyRealSave(source);
             TestDifficultyPage();
         }),
        SingleUnit("editor-isolation", 1,
         [=] {
             TestDiscovery(base);
             TestEditorModel(base);
             TestEditorCharacterNavigation(base);
             TestEditorNavigationModel();
         }),
        SingleUnit("editor-apply-discard", 2,
         [=] {
             TestApplyAll(base);
             TestGoldEditing(base);
             TestEditorDirtyFields();
             TestEditorBuildChoice();
             TestEditorNumbers();
         }),
        SingleUnit("editor-identity", 1,
         [=] {
             TestInstanceKeys();
             TestRuntimeInstances(base);
             TestLooksBelongToCharacters(base);
             TestCustomStore(base);
             TestAppearanceHandlers();
             TestWizardMenuPortraitSelection();
             TestAppearanceStubs();
         }),
        SingleUnit("editor-appearance-store", 1, [=] { TestAppearanceStore(base); }),
        SingleUnit("editor-wizard-hood", 2, [=] { TestWizardHoodStyle(base); TestWizardHoodArt(source); }),
        SingleUnit("editor-looks", 1,
         [=] {
             TestCustomOverrideModel(base);
             TestAppearanceLooks();
             TestAppearanceLoader();
             TestPartMappingTables();
             TestPartCapabilities();
             TestSharedPieces();
             TestRandomColors();
             TestCustomParts();
             TestRecolor();
             TestWeaponEntries();
             TestColorPickerModel();
             TestRegionMapFile();
             TestFighterHornBuildDiscovery(base);
         }),
        SingleUnit("editor-art", 1,
         [] {
             TestBc7Decode();
             TestFtxDecode();
             TestMbsParse();
             TestSpriteRender();
             TestNativeColor();
             TestBc7Encode();
         }),
        SingleUnit("editor-localization", 1, [=] { TestPortugueseColorNames(base, source); TestLauncherLanguageColorNames(source); TestMalformedColorNames(base); }),
        SingleUnit("editor-ui-model", 1,
         [] {
             TestAppearanceUx();
             TestEditorSections();
             TestEditorLayoutAudit();
             TestActionRow();
             TestEditorHeaderLayout();
             TestEditorResponsiveLayout();
             TestEditorNumberControlLook();
             TestEditorSummary();
             TestEditorHeaderRow();
             TestEditorCompactLayout();
             TestEditorFixedLayout();
             TestSaveDataText();
             TestIdentityHeaderLayout();
             TestCompactSummary();
         }),
        {"appearance-translation", false, TranslationUnits(base, source)},
        {"editor-real-save", true, {{"all", 1, {}, [=] { TestRealSave(source); }}}},
        {"editor-real-art", true, RealArtUnits(base, source)},
        {"editor-real-hooks", true, {{"all", 1, {}, [=] { TestAppearanceSites(source); }}}},
        {"editor-real-overlay", true, RealOverlayUnits(base, source)},
        {"editor-real-parts", true, RealPartsUnits(base, source)},
        {"editor-real-poses", true, RealPoseUnits(base, source)},
    };
}

long long MsSince(std::chrono::steady_clock::time_point started) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
}

testprogress::State UnitState(const EditorGroup& group, bool data, int failures) {
    return failures ? testprogress::State::kFail : group.needs_game && !data ? testprogress::State::kNoData : testprogress::State::kPass;
}

fs::path g_history_folder = fs::temp_directory_path(); // kept between runs
fs::path HistoryPath(const std::string& mode) { return g_history_folder / "dcp_test_progress" / ("save-editor-" + mode + ".txt"); }

// Runs the named groups (all when `selected` is empty) and prints one GROUP line each; returns the failures.
int RunEditorGroups(const fs::path& base, const fs::path& source, const std::set<std::string>& selected, const std::string& mode) {
    const bool data = GameDataPresent(source);
    const std::vector<EditorGroup> groups = EditorGroups(base, source);
    testprogress::Reporter::Options options;
    options.suite = "Character Editor";
    for (const EditorGroup& group : groups) {
        if (selected.empty() || selected.count(group.name)) options.groups.push_back(group.name);
    }
    const fs::path history_path = HistoryPath(mode);
    options.history = testprogress::LoadHistory(history_path);
    options.runner = testprogress::RunnerProgressRequested();
    options.interval_ms = testprogress::DefaultIntervalMs(options.runner, testprogress::StdoutInteractive());
    options.checks = [] { return int64_t(g_checks.load(std::memory_order_relaxed)); };
    testprogress::Reporter reporter(std::move(options));
    reporter.StartHeartbeat();
    for (const EditorGroup& group : groups) {
        if (!selected.empty() && !selected.count(group.name)) continue;
        const int checks = g_checks, failures = g_failures;
        reporter.BeginGroup(group.name);
        if (group.units.size() > 1) reporter.SetSteps(int(group.units.size()));
        const auto started = std::chrono::steady_clock::now();
        for (const EditorUnit& unit : group.units) {
            const auto unit_started = std::chrono::steady_clock::now();
            if (group.units.size() > 1) reporter.Step(unit.name);
            unit.run();
            if (group.units.size() > 1) std::printf("STEP|%s|%s|ms=%lld\n", group.name.c_str(), unit.name.c_str(), MsSince(unit_started));
        }
        const long long ms = MsSince(started);
        const testprogress::State state = UnitState(group, data, g_failures - failures);
        reporter.EndGroup(state, g_checks - checks, ms);
        std::printf("%s\n", testprogress::FormatGroupLine(group.name, state, g_checks - checks, ms).c_str());
        std::fflush(stdout);
    }
    reporter.Finish(history_path);
    return g_failures;
}

// One unit in this process, for RunSharded: its output, then the UNIT line that proves it ran to its end.
int RunEditorUnit(const fs::path& base, const fs::path& source, const std::string& id) {
    for (const EditorGroup& group : EditorGroups(base, source)) {
        for (const EditorUnit& unit : group.units) {
            if (group.name + "/" + unit.name != id) continue;
            testprogress::Reporter::Options options;
            options.suite = "unit";
            options.groups = {id};
            options.runner = true;
            options.interval_ms = 1'000;
            options.checks = [] { return int64_t(g_checks.load(std::memory_order_relaxed)); };
            testprogress::Reporter reporter(std::move(options));
            reporter.BeginGroup(id);
            reporter.StartHeartbeat();
            const auto started = std::chrono::steady_clock::now();
            unit.run();
            const long long ms = MsSince(started);
            reporter.StopHeartbeat();
            std::printf("UNIT|%s|%s|checks=%d|ms=%lld\n", id.c_str(), testprogress::StateName(UnitState(group, GameDataPresent(source), g_failures)), g_checks.load(), ms);
            return g_failures ? 1 : 0;
        }
    }
    std::printf("unknown unit %s\n", id.c_str());
    return 2;
}

// Measured peaks, rounded up.
int UnitMemoryMb(const EditorGroup& group, const EditorUnit& unit) {
    const auto named = [&](const char* prefix) { return unit.name.rfind(prefix, 0) == 0; };
    if (!group.needs_game) return unit.weight >= 20 ? 1300 : 150;
    if (named("elf-materials")) return 1050;
    if (named("custom-")) return 850;
    if (named("horns-") || unit.name == "dwarf" || named("cache-version")) return unit.weight > 1 ? 750 : 150;
    return unit.weight < 15 ? 450 : 600;
}

struct UnitReport {
    testprogress::State state = testprogress::State::kFail;
    long long checks = 0;
    long long ms = 0;
    bool complete = false;
};

// The release groups, each unit in a process and a temporary folder of its own. Output is printed whole, in the order of
// the groups, so it reads the same on every run.
int RunSharded(const std::string& program, const fs::path& work, const fs::path& source, const std::string& mode, int jobs) {
    const std::vector<EditorGroup> groups = EditorGroups(work, source);
    std::vector<testshards::Unit> units;
    std::vector<size_t> owner;
    for (size_t g = 0; g < groups.size(); ++g) {
        for (const EditorUnit& unit : groups[g].units) {
            units.push_back({groups[g].name + "/" + unit.name, unit.after, unit.weight, UnitMemoryMb(groups[g], unit)});
            owner.push_back(g);
        }
    }
    const fs::path store = work / "region_store";
    fs::create_directories(store);
    const bool runner = testprogress::RunnerProgressRequested();
    const testprogress::History history = testprogress::LoadHistory(HistoryPath(mode));
    int64_t expected = 0;
    for (const EditorGroup& group : groups) {
        const auto known = history.find(group.name);
        if (known == history.end()) { expected = 0; break; }
        expected += known->second.checks;
    }
    const long long memory_mb = testshards::MemoryBudgetMb();
    std::printf("Character Editor: %zu units in %zu groups, %d at a time within %lld MB\n", units.size(), groups.size(), jobs, memory_mb);

    std::mutex mutex;
    std::map<std::string, int64_t> live_checks;
    std::vector<UnitReport> reports(units.size());
    std::vector<long long> first(groups.size(), -1), last(groups.size(), 0);
    std::vector<std::string> output(units.size());
    const auto started = std::chrono::steady_clock::now();
    const auto run = [&](const testshards::Unit& unit) {
        const size_t index = size_t(&*std::find_if(units.begin(), units.end(), [&](const testshards::Unit& u) { return u.id == unit.id; }) - units.data());
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (first[owner[index]] < 0) first[owner[index]] = MsSince(started);
        }
        const fs::path folder = work / ("u" + std::to_string(index));
        fs::create_directories(folder);
        testshards::Result result;
        UnitReport report;
        const std::string unit_mark = "UNIT|" + unit.id + "|";
        result.exit_code = testshards::RunProcess(program, {"unit", unit.id, folder.string(), store.string()}, [&](const std::string& line) {
            long long checks = 0;
            char state[16] = "";
            if (std::sscanf(line.c_str(), "@@dcp-progress checks=%lld", &checks) == 1) {
                std::lock_guard<std::mutex> lock(mutex);
                live_checks[unit.id] = checks;
            } else if (line.rfind(unit_mark, 0) == 0 && std::sscanf(line.c_str() + unit_mark.size(), "%15[^|]|checks=%lld|ms=%lld", state, &report.checks, &report.ms) == 3) {
                report.complete = true;
                report.state = std::string_view(state) == "PASS" ? testprogress::State::kPass
                               : std::string_view(state) == "NO_DATA" ? testprogress::State::kNoData : testprogress::State::kFail;
            } else {
                result.output += line + "\n";
            }
        });
        if (!report.complete || result.exit_code != 0) {
            report.state = testprogress::State::kFail;
            char note[256];
            std::snprintf(note, sizeof note, "FAIL unit %s: exit code %d%s\n", unit.id.c_str(), result.exit_code, report.complete ? "" : ", no result line");
            result.output += note;
        }
        std::error_code ec;
        fs::remove_all(folder, ec);
        std::lock_guard<std::mutex> lock(mutex);
        live_checks[unit.id] = report.checks;
        reports[index] = report;
        output[index] = result.output;
        last[owner[index]] = MsSince(started);
        return result;
    };
    std::vector<size_t> left(groups.size());
    for (const size_t g : owner) ++left[g];
    size_t printed = 0;
    std::vector<testprogress::Record> records(groups.size());
    testshards::Scheduler scheduler(units, run, [&](size_t index, const testshards::Result&) {
        std::lock_guard<std::mutex> lock(mutex);
        --left[owner[index]];
        for (; printed < groups.size() && left[printed] == 0; ++printed) {
            testprogress::Record& record = records[printed];
            record = {groups[printed].name, testprogress::State::kPass, 0, last[printed] - first[printed]};
            long long work_ms = 0;
            for (size_t i = 0; i < units.size(); ++i) {
                if (owner[i] != printed) continue;
                std::fputs(output[i].c_str(), stdout);
                if (groups[printed].units.size() > 1) std::printf("STEP|%s|%s|ms=%lld\n", record.name.c_str(), groups[printed].units[i - size_t(std::find(owner.begin(), owner.end(), printed) - owner.begin())].name.c_str(), reports[i].ms);
                record.checks += reports[i].checks;
                work_ms += reports[i].ms;
                if (reports[i].state == testprogress::State::kFail) record.state = testprogress::State::kFail;
                else if (reports[i].state == testprogress::State::kNoData && record.state == testprogress::State::kPass) record.state = testprogress::State::kNoData;
            }
            std::printf("%s|units=%zu|work_ms=%lld\n", testprogress::FormatGroupLine(record.name, record.state, record.checks, record.ms).c_str(),
                        groups[printed].units.size(), work_ms);
            std::fflush(stdout);
        }
    });

    std::atomic<bool> done{false};
    std::thread heartbeat([&] {
        const int64_t interval = testprogress::DefaultIntervalMs(runner, testprogress::StdoutInteractive());
        auto shown = std::chrono::steady_clock::now();
        while (!done) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (MsSince(shown) < interval) continue;
            shown = std::chrono::steady_clock::now();
            std::string running;
            for (const std::string& id : scheduler.Running()) running += (running.empty() ? "" : ", ") + id.substr(id.find('/') + 1);
            const size_t finished = scheduler.Finished();
            std::lock_guard<std::mutex> lock(mutex);
            int64_t checks = 0;
            for (const auto& [id, count] : live_checks) checks += count;
            const std::string detail = std::to_string(finished) + "/" + std::to_string(units.size()) + " units: " + running;
            if (runner) {
                std::printf("@@dcp-progress checks=%lld%s detail=%s\n", static_cast<long long>(checks),
                            expected > 0 ? (" total=" + std::to_string(expected) + " estimate=1").c_str() : "", detail.c_str());
            } else {
                std::printf("RUNNING Character Editor %s | %s | checks %s\n", testprogress::FormatElapsed(MsSince(started)).c_str(), detail.c_str(),
                            testprogress::FormatCount(checks).c_str());
            }
            std::fflush(stdout);
        }
    });
    const std::vector<testshards::Result> results = scheduler.Run(jobs, memory_mb);
    done = true;
    heartbeat.join();

    testprogress::History merged = history;
    int failures = 0;
    std::printf("Character Editor timing\n");
    for (const testprogress::Record& record : records) {
        std::printf("  %-36s %-8s %8s  %s checks\n", record.name.c_str(), testprogress::StateName(record.state), testprogress::FormatDuration(record.ms).c_str(),
                    testprogress::FormatCount(record.checks).c_str());
        g_checks += int(record.checks);
        if (record.state == testprogress::State::kFail) ++failures;
        else if (record.state == testprogress::State::kPass && record.ms > 0) merged[record.name] = {record.checks, record.ms};
    }
    std::printf("  %-36s %-8s %8s\n", "Total", "", testprogress::FormatElapsed(MsSince(started)).c_str());
    std::vector<size_t> slowest(units.size());
    for (size_t i = 0; i < slowest.size(); ++i) slowest[i] = i;
    std::stable_sort(slowest.begin(), slowest.end(), [&](size_t a, size_t b) { return reports[a].ms > reports[b].ms; });
    std::printf("  Slowest units:\n");
    for (size_t i = 0; i < slowest.size() && i < 5; ++i) {
        std::printf("  %zu. %-48s %s\n", i + 1, units[slowest[i]].id.c_str(), testprogress::FormatDuration(reports[slowest[i]].ms).c_str());
    }
    for (size_t i = 0; i < units.size(); ++i) {
        if (!results[i].ran) {
            std::printf("FAIL unit %s never ran\n", units[i].id.c_str());
            ++failures;
        }
    }
    if (failures == 0) testprogress::SaveHistory(HistoryPath(mode), merged);
    g_failures += failures;
    return failures;
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "all";
#ifdef DCP_SOURCE_DIR
    const fs::path source = DCP_SOURCE_DIR;
#else
    const fs::path source;
#endif
    if (mode == "unit" && argc == 5) {
#ifdef _WIN32
        _putenv_s("TMP", argv[3]);
        _putenv_s("TEMP", argv[3]);
#else
        setenv("TMPDIR", argv[3], 1);
#endif
        g_region_store = argv[4];
        const fs::path base = fs::temp_directory_path() / "dcp_save_editor_tests";
        fs::create_directories(base);
        return RunEditorUnit(base, source, argv[2]);
    }
    const PrivateTemp temp("dcp-save-editor-tests");
    const int jobs = testshards::JobsFromEnvironment();
    const bool sharded = mode == "release" && jobs > 1;
    const fs::path base = fs::temp_directory_path() / (sharded ? "dcp_save_editor_shards" : "dcp_save_editor_tests");
    fs::create_directories(base);
    g_region_store = base / "region_store";
    g_synthetic_only = argc > 2 && std::strcmp(argv[2], "synthetic") == 0;
    std::set<std::string> selected;
    if (mode == "appearance-translation") {
        selected = {"appearance-translation"};
    } else if (mode == "crc") {
        selected = {"editor-save-crc"};
    } else if (mode == "localization") {
        selected = {"editor-localization"};
    } else if (mode == "appearance-store") {
        selected = {"editor-appearance-store"};
    } else if (mode == "wizard-hood") {
        selected = {"editor-wizard-hood"};
    } else if (mode == "appearance-poses") {
        selected = {"editor-identity", "editor-looks", "editor-real-hooks", "editor-real-poses"};
    } else if (mode == "release") {
        for (const EditorGroup& group : EditorGroups(base, source)) selected.insert(group.name);
    } else if (mode == "quick") {
        g_synthetic_only = true;
        for (const EditorGroup& group : EditorGroups(base, source)) {
            if (!group.needs_game) selected.insert(group.name);
        }
    } else if (mode == "units") {
        for (const EditorGroup& group : EditorGroups(base, source)) {
            for (const EditorUnit& unit : group.units) std::printf("%s/%s\n", group.name.c_str(), unit.name.c_str());
        }
        return 0;
    } else if (mode != "all") {
        std::printf("usage: dcp-save-editor-tests [all | release | quick | crc | localization | appearance-store | wizard-hood | appearance-poses | appearance-translation [synthetic] | units]\n"
                    "DCP_TEST_JOBS=N runs the release units in N processes at a time.\n");
        return 2;
    }
    if (sharded) RunSharded(argv[0], base, source, mode, jobs);
    else RunEditorGroups(base, source, selected, mode);
    std::printf("%d checks, %d failed\n", g_checks.load(), g_failures);
    return g_failures ? 1 : 0;
}
