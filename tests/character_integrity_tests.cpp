// Focused headless tests of Character Integrity (launcher/character_integrity.h): the file, the bits, the save
// key, the Editor classification through ApplyAll, the character_overrides.dat backfill and the launcher hello.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <new>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>

#include "appearance_custom.h"
#include "game_profile.h"
#include "hp_override.h"
#include "net/json.h"
#include "net/lobby_link.h"
#include "save_data.h"
#include "save_discovery.h"
#include "save_edit.h"
#include "character_integrity.h"

// tests/cxx_exception_capture.cpp
bool CaptureThrownTypeName(void (*thrower)(), char* out, size_t size);

// Armed, an allocation of at least this many bytes fails as on a Windows out of commit (DCP-5C97NY).
std::atomic<size_t> g_failing_allocation{0};

void* operator new(std::size_t size) {
    const size_t failing = g_failing_allocation.load(std::memory_order_relaxed);
    if (failing && size >= failing) throw std::bad_alloc();
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

namespace fs = std::filesystem;
using namespace dcp;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* expr, int line) {
    ++g_checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

constexpr uint32_t kCheat = kIntegrityCheatUsed;
constexpr uint32_t kEditor = kIntegrityInventoryEditorUsed;
const SaveKey kUsa{"CUSA10454", "SAVEDATA00"};

void PutU16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = uint8_t(v);
    b[off + 1] = uint8_t(v >> 8);
}

void PutU32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    for (size_t i = 0; i < 4; ++i) b[off + i] = uint8_t(v >> (8 * i));
}

std::vector<uint8_t> ReadFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void WriteFile(const fs::path& path, const std::vector<uint8_t>& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

size_t RecordBase(int slot, int index) {
    return size_t(slot) * kDataSlotStride + kCharacterOffset + size_t(index) * kCharacterStride;
}

std::vector<uint8_t> MakeSave() {
    std::vector<uint8_t> bytes(kSaveFileSize, 0);
    PutU32(bytes, kSaveMagicOffset, kSaveMagic);
    for (size_t s = 0; s < kDataSlotCount; ++s) {
        for (size_t c = 0; c < kCharacterCount; ++c) PutU32(bytes, RecordBase(int(s), int(c)), kEmptyRecordFill);
    }
    const size_t base = RecordBase(0, 0);
    std::memset(bytes.data() + base, 0, kCharacterStride);
    PutU16(bytes, base + kCharHpCurrent, 300);
    PutU16(bytes, base + kCharHpMax, 300);
    PutU16(bytes, base + kCharStrength, 100);
    bytes[base + kCharLevel] = 9;
    bytes[base + kCharClass] = uint8_t(CharacterClass::kFighter);
    for (size_t i = 0; i < kCharIdentityBytes; ++i) bytes[base + kCharIdentity + i] = uint8_t(0x21 + i);
    std::memcpy(bytes.data() + base + kCharName, "HERO", 4);
    std::memcpy(bytes.data() + base + kCharNameSecond, "HERO", 4);
    PutU32(bytes, 0, SaveCrc32(bytes));
    return bytes;
}

fs::path SaveFile(const fs::path& user, const SaveKey& key) {
    return user / "savedata" / "1" / key.title_id / key.save_dir / "SAVE0.DAT";
}

fs::path FreshUser(const fs::path& root, const char* name, const SaveKey& key = kUsa) {
    const fs::path user = root / name;
    fs::remove_all(user);
    WriteFile(SaveFile(user, key), MakeSave());
    return user;
}

SaveEdit OpenEdit(const fs::path& user, const SaveKey& key = kUsa) {
    for (DiscoveredSave& save : DiscoverSaves(user, key.title_id)) {
        if (save.dir_name == key.save_dir) return SaveEdit(std::move(save), BackupFolder(user));
    }
    CHECK(false);
    return SaveEdit(DiscoveredSave{}, BackupFolder(user));
}

uint32_t StoredFlags(const fs::path& user, const SaveKey& key = kUsa) {
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user));
    CHECK(store.Load());
    return store.Flags(key);
}

ApplyOutcome Apply(const fs::path& user, SaveEdit& edit, CustomStore& custom_working, CustomStore& custom_saved,
                   const SaveKey& key = kUsa) {
    CharacterOverrideStore override_saved(CharacterOverrideStorePath(user));
    CHECK(override_saved.Load());
    CharacterOverrideStore override_next = override_saved;
    SyncCharacterOverrides(override_next, edit.working(), edit.persisted(), key.title_id, key.save_dir);
    const IntegrityTarget target{user, key};
    return ApplyAll(&edit, custom_working, custom_saved, &override_next, &override_saved, &target);
}

ApplyOutcome Apply(const fs::path& user, SaveEdit& edit) {
    CustomStore custom(CustomStorePath(user));
    CHECK(custom.Load());
    return Apply(user, edit, custom, custom);
}

void TestFormat(const fs::path& root) {
    CharacterIntegrityStore a(root / "a.dat"), b(root / "b.dat");
    a.Mark({"CUSA10454", "SAVEDATA00"}, kEditor);
    a.Mark({"CUSA07001", "SAVEDATA00"}, kCheat);
    a.Mark({"CUSA10454", "SAVEDATA01"}, kCheat);
    b.Mark({"CUSA10454", "SAVEDATA01"}, kCheat);
    b.Mark({"CUSA07001", "SAVEDATA00"}, kCheat);
    b.Mark({"CUSA10454", "SAVEDATA00"}, kEditor);
    const std::vector<uint8_t> bytes = a.Serialize();
    CHECK(bytes == b.Serialize()); // deterministic whatever the marking order
    CHECK(bytes.size() > 12 && std::memcmp(bytes.data(), "DCPI", 4) == 0 && bytes[4] == 1 && bytes[5] == 0 && bytes[8] == 3);
    CharacterIntegrityStore parsed(root / "c.dat");
    CHECK(parsed.Parse(bytes) && parsed.entries() == a.entries() && parsed.Serialize() == bytes);
    CHECK((parsed.entries().front().first == SaveKey{"CUSA07001", "SAVEDATA00"}));
    CHECK(parsed.Flags({"CUSA10454", "SAVEDATA00"}) == kEditor && parsed.TitleFlags("CUSA10454") == (kCheat | kEditor));
    CHECK(parsed.Flags({"CUSA10209", "SAVEDATA00"}) == 0);

    CharacterIntegrityStore empty(root / "d.dat");
    CHECK(empty.Parse(empty.Serialize()) && empty.entries().empty());

    // Invalid keys and bits are never recorded.
    CharacterIntegrityStore invalid(root / "e.dat");
    invalid.Mark({"", "SAVEDATA00"}, kCheat);
    invalid.Mark({"CUSA10454", "../x"}, kCheat);
    invalid.Mark({"CUSA10454", "A|B"}, kCheat);
    invalid.Mark({"CUSA10454", "SAVEDATA00"}, 0);
    invalid.Mark({"CUSA10454", "SAVEDATA00"}, 4);
    CHECK(invalid.entries().empty());
}

void TestVersionsAndCorruption(const fs::path& root) {
    CharacterIntegrityStore good(root / "good.dat");
    good.Mark(kUsa, kCheat);
    const std::vector<uint8_t> valid = good.Serialize();
    const auto rejects = [&](std::vector<uint8_t> bytes, const char* what) {
        CharacterIntegrityStore store(root / "x.dat");
        const bool parsed = store.Parse(bytes);
        CHECK(!parsed && !store.error().empty());
        if (parsed) std::fprintf(stderr, "accepted: %s\n", what);
    };
    std::vector<uint8_t> newer = valid;
    newer[4] = 5;
    rejects(newer, "newer version");
    std::vector<uint8_t> magic = valid;
    magic[0] = 'X';
    rejects(magic, "magic");
    rejects(std::vector<uint8_t>(valid.begin(), valid.end() - 1), "truncated");
    std::vector<uint8_t> trailing = valid;
    trailing.push_back(0);
    rejects(trailing, "trailing");
    std::vector<uint8_t> zero = valid;
    zero[zero.size() - 4] = 0;
    rejects(zero, "zero flags");
    std::vector<uint8_t> unknown_bit = valid;
    unknown_bit[unknown_bit.size() - 4] = 5;
    rejects(unknown_bit, "unknown bit");
    rejects({}, "empty");

    CharacterIntegrityStore unsorted(root / "u.dat");
    unsorted.Mark({"CUSA10454", "SAVEDATA01"}, kCheat);
    unsorted.Mark({"CUSA10454", "SAVEDATA00"}, kCheat);
    std::vector<uint8_t> swapped = unsorted.Serialize();
    const size_t first = 12, record = 1 + 9 + 1 + 10 + 4;
    std::vector<uint8_t> reordered(swapped.begin(), swapped.begin() + first);
    reordered.insert(reordered.end(), swapped.begin() + first + record, swapped.end());
    reordered.insert(reordered.end(), swapped.begin() + first, swapped.begin() + first + record);
    rejects(reordered, "unsorted");
    std::vector<uint8_t> duplicate(swapped.begin(), swapped.begin() + first + record);
    duplicate.insert(duplicate.end(), swapped.begin() + first, swapped.begin() + first + record);
    rejects(duplicate, "duplicate");

    // A newer or corrupt file is never overwritten, and the state it holds is unknown, never clean.
    for (const std::vector<uint8_t>& bytes : {newer, trailing}) {
        const fs::path user = FreshUser(root, "kept");
        const fs::path path = CharacterIntegrityStorePath(user);
        WriteFile(path, bytes);
        std::string error;
        CHECK(MarkSaveIntegrity(user, kUsa, kEditor, &error) == MarkResult::kFailed && !error.empty());
        CHECK(ReadFile(path) == bytes);
        CharacterIntegrityStore store(path);
        CHECK(!store.Load() && !store.Save() && ReadFile(path) == bytes);
        CHECK(!SaveIntegrityFlags(user, DiscoverSaves(user, "CUSA10454"), "CUSA10454", "SAVEDATA00"));
        CHECK(SessionIntegrityFlags(user, "CUSA10454", "SAVEDATA00") == -1 && SessionIntegrityFlags(user, "CUSA10454", "") == -1);
        SaveEdit edit = OpenEdit(user);
        CHECK(edit.working().SetGold(0, 1234));
        const ApplyOutcome outcome = Apply(user, edit);
        CHECK(!outcome.ok() && outcome.integrity_failed && outcome.save == SaveEdit::Result::kNothingToApply);
        CHECK(SaveModel::FromFile(SaveFile(user, kUsa)).Slot(0)->gold == 0 && ReadFile(path) == bytes);
    }
}

void TestPersistence(const fs::path& root) {
    const fs::path user = root / "persist";
    fs::remove_all(user);
    CHECK(MarkSaveIntegrity(user, kUsa, kCheat) == MarkResult::kMarked);
    CHECK(StoredFlags(user) == kCheat);
    CHECK(MarkSaveIntegrity(user, kUsa, kCheat) == MarkResult::kAlreadySet);
    CHECK(MarkSaveIntegrity(user, kUsa, kEditor) == MarkResult::kMarked && StoredFlags(user) == (kCheat | kEditor));
    CHECK(MarkSaveIntegrity(user, kUsa, kCheat) == MarkResult::kAlreadySet && StoredFlags(user) == (kCheat | kEditor));
    CHECK(MarkSaveIntegrity(user, {"", "SAVEDATA00"}, kCheat) == MarkResult::kFailed);
    CHECK(MarkSaveIntegrity(user, kUsa, 0) == MarkResult::kFailed);
    int others = 0;
    for (const fs::directory_entry& entry : fs::directory_iterator(user)) {
        const fs::path name = entry.path().filename();
        others += name != "online_integrity.dat" && name != "online_integrity.dat.lock";
    }
    CHECK(others == 0); // no temporary file is left behind
    CharacterIntegrityStore reread(CharacterIntegrityStorePath(user));
    CHECK(reread.Load() && reread.Serialize() == ReadFile(CharacterIntegrityStorePath(user)));

    CHECK(MarkSaveIntegrity(user, {"CUSA10209", "SAVEDATA00"}, kCheat) == MarkResult::kMarked);
    CHECK(StoredFlags(user, {"CUSA10209", "SAVEDATA00"}) == kCheat);
    CHECK(dcp_session_integrity_flags(user.string().c_str(), "CUSA10209", "SAVEDATA00") == 1);
    CHECK(dcp_session_integrity_flags(user.string().c_str(), "CUSA10209", nullptr) == 1);
    CHECK(dcp_session_integrity_flags(user.string().c_str(), "", nullptr) == -1);
}

void TestAccumulationAndIsolation(const fs::path& root) {
    const fs::path user = root / "bits";
    fs::remove_all(user);
    const SaveKey hk{"CUSA10209", "SAVEDATA00"}, second{"CUSA10454", "SAVEDATA01"};
    CHECK(StoredFlags(user) == 0);
    MarkSaveIntegrity(user, kUsa, kCheat);
    CHECK(StoredFlags(user) == 1);
    MarkSaveIntegrity(user, kUsa, kEditor);
    CHECK(StoredFlags(user) == 3);
    MarkSaveIntegrity(user, hk, kEditor);
    CHECK(StoredFlags(user, hk) == 2);
    MarkSaveIntegrity(user, hk, kCheat);
    CHECK(StoredFlags(user, hk) == 3);
    CHECK(StoredFlags(user, second) == 0 && StoredFlags(user, {"CUSA07001", "SAVEDATA00"}) == 0);
    MarkSaveIntegrity(user, second, kCheat);
    CHECK(StoredFlags(user, second) == 1 && StoredFlags(user) == 3 && StoredFlags(user, hk) == 3);
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user));
    CHECK(store.Load());
    store.Mark(kUsa, 0);
    store.Mark(kUsa, kCheat);
    CHECK(store.Flags(kUsa) == 3 && store.TitleFlags("CUSA10454") == 3 && store.TitleFlags("CUSA10209") == 3);
}

void TestClassification() {
    const SaveModel before = SaveModel::FromBytes(MakeSave());
    CHECK(before.valid());
    const auto changed = [&](auto edit) {
        SaveModel after = before;
        CHECK(edit(after));
        return !GameplayEditScopes(before, after).empty();
    };
    CHECK(GameplayEditScopes(before, before).empty());
    CHECK(!changed([](SaveModel& m) { return m.SetName(0, 0, "ZED"); }));
    CHECK(!changed([](SaveModel& m) { return m.SetColor(0, 0, 3); }));
    CHECK(!changed([](SaveModel& m) { return m.SetName(0, 0, "ZED") && m.SetColor(0, 0, 4); }));
    CHECK(changed([](SaveModel& m) { return m.SetLevel(0, 0, 50); }));
    CHECK(changed([](SaveModel& m) { return m.SetSkillPoints(0, 0, 99); }));
    CHECK(changed([](SaveModel& m) { return m.SetHp(0, 0, 100, 300); }));
    CHECK(changed([](SaveModel& m) { return m.SetHp(0, 0, 300, 900); }));
    CHECK(changed([](SaveModel& m) { return m.SetGold(0, 5000); }));
    CHECK(changed([](SaveModel& m) { return m.SetDifficulty(0, 0, 2); }));
    const CharacterStats native = before.Character(0, 0)->stats;
    for (int field = 0; field < 6; ++field) {
        CHECK(changed([&](SaveModel& m) {
            CharacterStats stats = native;
            uint16_t* values[] = {&stats.strength, &stats.constitution, &stats.dexterity, &stats.intelligence,
                                  &stats.magic_resistance, &stats.luck};
            *values[field] = 777;
            return m.SetStats(0, 0, stats);
        }));
    }
    // A byte no Editor field names yet still counts: anything outside the cosmetic bytes is gameplay.
    SaveModel raw = before;
    raw.bytes()[RecordBase(0, 0) + 0x300] ^= 1;
    CHECK(!GameplayEditScopes(before, raw).empty());
    SaveModel crc_only = before;
    crc_only.bytes()[0] ^= 0xFF;
    CHECK(GameplayEditScopes(before, crc_only).empty());
}

void TestEditorApply(const fs::path& root) {
    // Name, native colour and custom appearance never mark; a gameplay field does, once applied.
    const fs::path user = FreshUser(root, "editor");
    {
        SaveEdit edit = OpenEdit(user);
        CHECK(edit.working().SetName(0, 0, "ZED") && edit.working().SetColor(0, 0, 2));
        CHECK(Apply(user, edit).ok() && !fs::exists(CharacterIntegrityStorePath(user)));
    }
    {
        CustomStore saved(CustomStorePath(user));
        CHECK(saved.Load());
        CustomStore working = saved;
        CustomLook look;
        look.enabled = true;
        working.Set({kUsa.title_id, kUsa.save_dir, 0, 0, CharacterClass::kFighter}, look);
        SaveEdit edit = OpenEdit(user);
        const ApplyOutcome outcome = Apply(user, edit, working, saved);
        CHECK(outcome.ok() && outcome.custom_written && !outcome.integrity_marked && !fs::exists(CharacterIntegrityStorePath(user)));
    }
    {
        const SaveEdit opened = OpenEdit(user); // opening only
        CHECK(!opened.dirty());
        SaveEdit pending = OpenEdit(user);
        CHECK(pending.working().SetLevel(0, 0, 80));
        pending.Discard();
        CHECK(!pending.dirty() && Apply(user, pending).ok() && !fs::exists(CharacterIntegrityStorePath(user)));
    }
    {
        SaveEdit invalid = OpenEdit(user);
        std::vector<uint8_t> bytes(invalid.working().bytes().begin(), invalid.working().bytes().end());
        PutU16(bytes, RecordBase(0, 0) + kCharHpCurrent, 900); // current above max: refused
        PutU32(bytes, 0, SaveCrc32(bytes));
        invalid.working() = SaveModel::FromBytes(bytes);
        const ApplyOutcome refused = Apply(user, invalid);
        CHECK(!refused.ok() && refused.save == SaveEdit::Result::kInvalidHp);
        CharacterIntegrityStore undone(CharacterIntegrityStorePath(user));
        CHECK(undone.Load() && undone.entries().empty() && undone.scoped().empty());
    }
    {
        SaveEdit stale = OpenEdit(user);
        CHECK(stale.working().SetGold(0, 999));
        std::vector<uint8_t> moved = ReadFile(SaveFile(user, kUsa));
        PutU32(moved, size_t(0) * kDataSlotStride + kDataSlotGoldOffset, 5);
        PutU32(moved, 0, SaveCrc32(moved));
        WriteFile(SaveFile(user, kUsa), moved); // the game wrote the save meanwhile
        const ApplyOutcome outcome = Apply(user, stale);
        CHECK(!outcome.ok() && outcome.save == SaveEdit::Result::kStale && outcome.rolled_back);
        CharacterIntegrityStore undone(CharacterIntegrityStorePath(user));
        CHECK(undone.Load() && undone.entries().empty() && undone.scoped().empty());
    }
    {
        SaveEdit edit = OpenEdit(user);
        CHECK(edit.working().SetLevel(0, 0, 80));
        const ApplyOutcome outcome = Apply(user, edit);
        CHECK(outcome.ok() && outcome.integrity_marked && StoredFlags(user) == kEditor);
        SaveEdit again = OpenEdit(user);
        CHECK(again.working().SetLevel(0, 0, 90));
        const ApplyOutcome second = Apply(user, again);
        CHECK(second.ok() && !second.integrity_marked && StoredFlags(user) == kEditor);
        SaveEdit gold = OpenEdit(user);
        CHECK(gold.working().SetGold(0, 777));
        const ApplyOutcome shared = Apply(user, gold);
        CHECK(shared.ok() && shared.integrity_marked && StoredFlags(user) == kEditor);
    }
    // A failed Apply after an earlier mark keeps the earlier mark.
    {
        MarkSaveIntegrity(user, kUsa, kCheat);
        SaveEdit stale = OpenEdit(user);
        CHECK(stale.working().SetGold(0, 4));
        std::vector<uint8_t> moved = ReadFile(SaveFile(user, kUsa));
        PutU32(moved, kDataSlotGoldOffset, 6);
        PutU32(moved, 0, SaveCrc32(moved));
        WriteFile(SaveFile(user, kUsa), moved);
        CHECK(Apply(user, stale).save == SaveEdit::Result::kStale && StoredFlags(user) == 3);
    }
}

// The Appearance Editor is never a gameplay change: every cosmetic control, applied, leaves the character clean.
void TestAppearanceNeverMarks(const fs::path& root) {
    const fs::path user = FreshUser(root, "appearance_only");
    const CustomKey fighter{kUsa.title_id, kUsa.save_dir, 0, 0, CharacterClass::kFighter};
    std::array<uint8_t, kCharIdentityBytes> identity{};
    for (size_t i = 0; i < identity.size(); ++i) identity[i] = uint8_t(0x21 + i);
    std::mt19937 random(7);
    const auto apply_look = [&](const std::function<void(CustomLook&)>& change) {
        CustomStore saved(CustomStorePath(user));
        CHECK(saved.Load());
        CustomStore working = saved;
        CustomLook look = working.Get(fighter, identity).value_or(CustomLook{true, 0, {}});
        look.identity = identity;
        change(look);
        working.Set(fighter, look);
        SaveEdit edit = OpenEdit(user);
        const ApplyOutcome outcome = Apply(user, edit, working, saved);
        CHECK(outcome.ok() && !outcome.integrity_marked);
    };
    apply_look([](CustomLook& look) { look.SetPartColor("helmet", Rgb{10, 20, 30}); });   // custom colour
    apply_look([](CustomLook& look) { look.SetPartHidden("helmet", true); });             // Hide Helmet, Fighter style
    apply_look([](CustomLook& look) { look.SetPartColor("sword", Rgb{200, 0, 0}); });     // weapon look
    apply_look([](CustomLook& look) { look.SetPartColor("shield", Rgb{0, 200, 0}); });    // shield look
    apply_look([&](CustomLook& look) { look.RandomizeColors(CharacterClass::kFighter, random); }); // Randomize
    apply_look([](CustomLook& look) { look.ResetOverrides(); });                          // Reset
    {
        CustomStore saved(CustomStorePath(user));
        CHECK(saved.Load());
        CustomStore working = saved;
        CustomLook hood{true, 0, {}};
        hood.SetWizardHoodStyle(HoodStyle::kUp);
        hood.identity = identity;
        working.Set({kUsa.title_id, kUsa.save_dir, 0, 0, CharacterClass::kWizard}, hood); // Wizard Hood Style
        SaveEdit edit = OpenEdit(user);
        CHECK(edit.working().SetName(0, 0, "RENAMED") && edit.working().SetColor(0, 0, 3)); // name, native colour
        const ApplyOutcome outcome = Apply(user, edit, working, saved);
        CHECK(outcome.ok() && outcome.custom_written && !outcome.integrity_marked);
    }
    CHECK(!fs::exists(CharacterIntegrityStorePath(user)) && SessionIntegrityFlags(user, "CUSA10454", "SAVEDATA00") == 0);

    // The Inventory Editor's gameplay fields still mark, beside the looks.
    SaveEdit edit = OpenEdit(user);
    CHECK(edit.working().SetLevel(0, 0, 50));
    CHECK(Apply(user, edit).integrity_marked && StoredFlags(user) == kEditor);
}

void TestReplacedSaveKeepsMark(const fs::path& root) {
    const fs::path user = FreshUser(root, "replaced");
    MarkSaveIntegrity(user, kUsa, kEditor);
    WriteFile(SaveFile(user, kUsa), MakeSave()); // a clean import or restore over the same container
    CHECK(SaveIntegrityFlags(user, DiscoverSaves(user, "CUSA10454"), "CUSA10454", "SAVEDATA00") == kEditor);
    fs::remove_all(SaveFile(user, kUsa).parent_path()); // even a deleted container keeps its mark for the next one
    CHECK(SessionIntegrityFlags(user, "CUSA10454", "SAVEDATA00") == int(kEditor));
    CHECK(SessionIntegrityFlags(user, "CUSA10454", "") == int(kEditor));
}

void TestOverrideBackfill(const fs::path& root) {
    const CustomKey hero{kUsa.title_id, kUsa.save_dir, 0, 0, CharacterClass::kFighter};
    const auto with_override = [&](const char* name, std::optional<std::array<uint8_t, kCharIdentityBytes>> identity,
                                   CharacterClass klass = CharacterClass::kFighter) {
        const fs::path user = FreshUser(root, name);
        CharacterOverrideStore store(CharacterOverrideStorePath(user));
        CharacterOverride entry;
        entry.Set(CHARACTER_OVERRIDE_MAX_HP, 4000);
        if (identity) entry.identity = *identity;
        CustomKey key = hero;
        key.klass = klass;
        store.Set(key, entry);
        CHECK(store.Save());
        return user;
    };
    std::array<uint8_t, kCharIdentityBytes> own{};
    for (size_t i = 0; i < own.size(); ++i) own[i] = uint8_t(0x21 + i);
    std::array<uint8_t, kCharIdentityBytes> other = own;
    other[0] ^= 0x40;

    const fs::path matched = with_override("backfill_matched", own);
    CHECK(!fs::exists(CharacterIntegrityStorePath(matched)));
    CHECK(SessionIntegrityFlags(matched, "CUSA10454", "SAVEDATA00") == int(kEditor));
    CHECK(StoredFlags(matched) == kEditor); // recorded, so it stays when the override goes
    fs::remove(CharacterOverrideStorePath(matched));
    CHECK(SessionIntegrityFlags(matched, "CUSA10454", "") == int(kEditor));

    // Files before version 3 have no identity: the same slot, class and values may belong to a character created later,
    // so the entry proves nothing and is kept, not applied.
    const fs::path later = with_override("backfill_unbound_later_character", std::nullopt);
    CHECK(SessionIntegrityFlags(later, "CUSA10454", "SAVEDATA00") == 0 && !fs::exists(CharacterIntegrityStorePath(later)));
    const fs::path legacy = FreshUser(root, "backfill_unbound");
    {
        CharacterOverrideStore store(CharacterOverrideStorePath(legacy));
        CharacterOverride entry;
        entry.Set(CHARACTER_OVERRIDE_MAX_HP, 300);
        entry.Set(CHARACTER_OVERRIDE_STRENGTH, 100);
        store.Set(hero, entry);
        CHECK(store.Save());
    }
    CHECK(SessionIntegrityFlags(legacy, "CUSA10454", "SAVEDATA00") == 0);
    {
        CharacterOverrideStore store(CharacterOverrideStorePath(legacy));
        CHECK(store.Load() && store.Get(hero) && !store.Get(hero)->Bound() && store.Get(hero)->max_hp == 300);
    }

    const fs::path stranger = with_override("backfill_other_identity", other);
    CHECK(SessionIntegrityFlags(stranger, "CUSA10454", "SAVEDATA00") == 0 && !fs::exists(CharacterIntegrityStorePath(stranger)));
    const fs::path wrong_class = with_override("backfill_other_class", own, CharacterClass::kElf);
    CHECK(SessionIntegrityFlags(wrong_class, "CUSA10454", "SAVEDATA00") == 0);

    // character_appearance.dat alone is never evidence.
    const fs::path appearance = FreshUser(root, "backfill_appearance");
    CustomStore looks(CustomStorePath(appearance));
    CustomLook look;
    look.enabled = true;
    looks.Set(hero, look);
    CustomKey wizard = hero;
    wizard.klass = CharacterClass::kWizard;
    look.SetWizardHoodStyle(HoodStyle::kUp);
    looks.Set(wizard, look);
    CHECK(looks.Save() && SessionIntegrityFlags(appearance, "CUSA10454", "SAVEDATA00") == 0);
    CHECK(!fs::exists(CharacterIntegrityStorePath(appearance)));

    // An unreadable character_overrides.dat leaves the state unknown unless the Editor bit is already recorded.
    const fs::path unreadable = FreshUser(root, "backfill_unreadable");
    WriteFile(CharacterOverrideStorePath(unreadable), {'J', 'U', 'N', 'K'});
    CHECK(SessionIntegrityFlags(unreadable, "CUSA10454", "SAVEDATA00") == -1);
    MarkSaveIntegrity(unreadable, kUsa, kEditor);
    CHECK(SessionIntegrityFlags(unreadable, "CUSA10454", "SAVEDATA00") == int(kEditor));
}

void TestHello(const fs::path& root) {
    net::Json hello = net::Json::Object();
    net::set_integrity_flags(hello, -1);
    CHECK(!hello.has("integrity_flags"));
    net::set_integrity_flags(hello, 4);
    CHECK(!hello.has("integrity_flags"));
    for (int flags = 0; flags <= 3; ++flags) {
        net::Json body = net::Json::Object();
        net::set_integrity_flags(body, flags);
        CHECK(body.has("integrity_flags") && body["integrity_flags"].as_int() == flags);
    }
    const std::optional<net::Json> reply =
        net::Json::parse(R"({"capabilities":{"save_integrity":true,"clean_online_required":true}})");
    CHECK(reply && net::save_integrity_capability(*reply) && net::clean_online_required(*reply));
    const std::optional<net::Json> old = net::Json::parse(R"({"capabilities":{"relay_supported":true}})");
    CHECK(old && !net::save_integrity_capability(*old) && !net::clean_online_required(*old));
    CHECK(net::save_integrity_refusal("save_integrity_marked") && net::save_integrity_refusal("save_integrity_unknown"));
    CHECK(!net::save_integrity_refusal("unauthorized") && !net::save_integrity_refusal("proto"));

    // Use distinct flags for each title. Base and update builds of the same title use one set of saves.
    const fs::path user = root / "hello";
    const std::map<std::string, uint32_t> title_flags{
        {"CUSA07001", kCheat},
        {"CUSA10209", kCheat | kEditor},
        {"CUSA10454", kEditor},
        {"CUSA10487", 0},
    };
    for (const auto& [title, flags] : title_flags) {
        const SaveKey key{title, "SAVEDATA00"};
        WriteFile(SaveFile(user, key), MakeSave());
        if (flags) CHECK(MarkSaveIntegrity(user, key, flags) == MarkResult::kMarked);
    }
    for (const GameBuild& build : SupportedBuilds()) {
        net::Json body = net::Json::Object();
        net::set_integrity_flags(body, SessionIntegrityFlags(user, build.title_id, ""));
        const auto expected = title_flags.find(build.title_id);
        CHECK(expected != title_flags.end() && body.has("integrity_flags") && body["integrity_flags"].as_int() == int(expected->second));
    }
    net::Json no_title = net::Json::Object();
    net::set_integrity_flags(no_title, SessionIntegrityFlags(user, "", ""));
    CHECK(!no_title.has("integrity_flags"));
}

} // namespace

// The Fighter of MakeSave and a Wizard in the next record of the same DATA slot.
std::vector<uint8_t> MakeTwoCharacterSave() {
    std::vector<uint8_t> bytes = MakeSave();
    const size_t base = RecordBase(0, 1);
    std::memset(bytes.data() + base, 0, kCharacterStride);
    PutU16(bytes, base + kCharHpCurrent, 200);
    PutU16(bytes, base + kCharHpMax, 200);
    bytes[base + kCharLevel] = 4;
    bytes[base + kCharClass] = uint8_t(CharacterClass::kWizard);
    for (size_t i = 0; i < kCharIdentityBytes; ++i) bytes[base + kCharIdentity + i] = uint8_t(0x51 + i);
    std::memcpy(bytes.data() + base + kCharName, "MAGE", 4);
    std::memcpy(bytes.data() + base + kCharNameSecond, "MAGE", 4);
    PutU32(bytes, 0, SaveCrc32(bytes));
    return bytes;
}

fs::path TwoCharacterUser(const fs::path& root, const char* name) {
    const fs::path user = root / name;
    fs::remove_all(user);
    WriteFile(SaveFile(user, kUsa), MakeTwoCharacterSave());
    return user;
}

std::string ScopeOf(const SaveModel& model, int slot, int index) {
    const CharacterView* character = model.Character(slot, index);
    CHECK(character != nullptr);
    const std::optional<std::string> scope = character ? CharacterScope(model, *character) : std::nullopt;
    CHECK(scope.has_value());
    return scope.value_or("");
}

int CharacterIntegrity(const fs::path& user, const std::string& scope) {
    return dcp_character_integrity(user.string().c_str(), kUsa.title_id.c_str(), kUsa.save_dir.c_str(), scope.c_str());
}

void TestCharacterScopes(const fs::path& root) {
    const SaveModel before = SaveModel::FromBytes(MakeTwoCharacterSave());
    CHECK(before.valid());
    const std::string fighter = ScopeOf(before, 0, 0), wizard = ScopeOf(before, 0, 1);
    CHECK(fighter != wizard && ValidScope(fighter) && ValidScope(wizard) && ValidScope(kSharedScope) && !ValidScope("x"));
    const auto scopes = [&](auto edit) {
        SaveModel after = before;
        CHECK(edit(after));
        return GameplayEditScopes(before, after);
    };
    using Scopes = std::vector<std::string>;
    CHECK(scopes([](SaveModel& m) { return m.SetName(0, 1, "WIZ") && m.SetColor(0, 1, 2); }).empty());
    CHECK((scopes([](SaveModel& m) { return m.SetLevel(0, 1, 60); }) == Scopes{wizard}));
    CHECK((scopes([](SaveModel& m) { return m.SetDifficulty(0, 1, 2); }) == Scopes{wizard}));
    CHECK((scopes([](SaveModel& m) { return m.SetGold(0, 5000); }) == Scopes{std::string(kSharedScope)}));
    Scopes both{fighter, wizard};
    std::sort(both.begin(), both.end());
    CHECK((scopes([](SaveModel& m) { return m.SetLevel(0, 0, 20) && m.SetSkillPoints(0, 1, 9); }) == both));
    SaveModel renamed = before;
    CHECK(renamed.SetName(0, 0, "ZED") && ScopeOf(renamed, 0, 0) == fighter);

    // The Editor changes the Wizard only: the Fighter of the same save stays clean, gold stays clean.
    const fs::path apply_user = TwoCharacterUser(root, "scopes_apply");
    SaveEdit edit = OpenEdit(apply_user);
    CHECK(edit.working().SetLevel(0, 1, 70));
    CHECK(Apply(apply_user, edit).ok());
    CHECK(CharacterIntegrity(apply_user, wizard) == int(kEditor) && CharacterIntegrity(apply_user, fighter) == 0);
    CHECK(SessionIntegrityFlags(apply_user, "CUSA10454", "SAVEDATA00") == int(kEditor));
    CharacterIntegrityStore applied(CharacterIntegrityStorePath(apply_user));
    CHECK(applied.Load() && applied.ScopeIntegrity(kUsa, kSharedScope) == 0 && applied.entries().empty());
    CHECK(ReadFile(CharacterIntegrityStorePath(apply_user))[4] == 2);

    // An individual cheat marks only its character; a gold cheat only the shared scope.
    const fs::path cheat_user = TwoCharacterUser(root, "scopes_cheat");
    const char* individual[] = {fighter.c_str()};
    CHECK(dcp_character_integrity_mark(cheat_user.string().c_str(), "CUSA10454", "SAVEDATA00", individual, 1, kCheat) == 1);
    CHECK(CharacterIntegrity(cheat_user, fighter) == int(kCheat) && CharacterIntegrity(cheat_user, wizard) == 0);
    CharacterIntegrityStore cheated(CharacterIntegrityStorePath(cheat_user));
    CHECK(cheated.Load() && cheated.ScopeIntegrity(kUsa, kSharedScope) == 0);
    const char* gold[] = {"shared"};
    CHECK(dcp_character_integrity_mark(cheat_user.string().c_str(), "CUSA10454", "SAVEDATA00", gold, 1, kCheat) == 1);
    CHECK(cheated.Load() && cheated.ScopeIntegrity(kUsa, kSharedScope) == int(kCheat));
    CHECK(CharacterIntegrity(cheat_user, wizard) == 0);
    const char* bad[] = {"x"};
    CHECK(dcp_character_integrity_mark(cheat_user.string().c_str(), "CUSA10454", "SAVEDATA00", bad, 1, kCheat) == 0);
    CHECK(MarkIntegrityScopes(cheat_user, kUsa, Scopes{wizard}, kEditor) == MarkResult::kMarked);
    CHECK(CharacterIntegrity(cheat_user, fighter) == int(kCheat) && CharacterIntegrity(cheat_user, wizard) == int(kEditor));
    CHECK(MarkIntegrityScopes(cheat_user, kUsa, Scopes{wizard}, kEditor) == MarkResult::kAlreadySet);
    CHECK(MarkIntegrityScopes(cheat_user, kUsa, Scopes{"not a scope"}, kEditor) == MarkResult::kFailed);
}

std::string NumberedScope(int n) {
    char id[33];
    std::snprintf(id, sizeof(id), "%032x", n);
    return id;
}

// A writer that cannot take the lock reports the failure and leaves the stored flags exactly as they were.
void TestBusyStoreKeepsItsFlags(const fs::path& root) {
    const fs::path user = root / "busy";
    fs::remove_all(user);
    const std::string fighter = NumberedScope(1), wizard = NumberedScope(2);
    CHECK(MarkIntegrityScopes(user, kUsa, std::vector<std::string>{wizard}, kEditor) == MarkResult::kMarked);
    const std::vector<uint8_t> before = ReadFile(CharacterIntegrityStorePath(user));
    std::string scope_error, save_error;
    MarkResult scope_result = MarkResult::kMarked, save_result = MarkResult::kMarked;
    CHECK(WithCharacterFileLock(CharacterIntegrityStorePath(user), [&] {
        scope_result = MarkIntegrityScopes(user, kUsa, std::vector<std::string>{fighter}, kCheat, &scope_error);
        save_result = MarkSaveIntegrity(user, kUsa, kCheat, &save_error);
        return true;
    }));
    CHECK(scope_result == MarkResult::kFailed && scope_error.find("busy") != std::string::npos);
    CHECK(save_result == MarkResult::kFailed && save_error.find("busy") != std::string::npos);
    CHECK(ReadFile(CharacterIntegrityStorePath(user)) == before);
    CharacterIntegrityStore kept(CharacterIntegrityStorePath(user));
    CHECK(kept.Load() && kept.ScopeFlags(kUsa, wizard) == kEditor && kept.ScopeFlags(kUsa, fighter) == 0);
    CHECK(MarkIntegrityScopes(user, kUsa, std::vector<std::string>{fighter}, kCheat) == MarkResult::kMarked);
    CHECK(kept.Load() && kept.ScopeFlags(kUsa, wizard) == kEditor && kept.ScopeFlags(kUsa, fighter) == kCheat);
}

// The launcher, the game and a second game instance write the same file: every writer's marks survive, and an Editor
// rollback takes back only its own bits.
void TestConcurrentWriters(const fs::path& root) {
    const fs::path user = root / "concurrent";
    fs::remove_all(user);
    constexpr int kWriters = 6, kEach = 12;
    std::vector<std::thread> writers;
    std::vector<int> failed(kWriters, 0);
    std::vector<std::string> first_failure(kWriters);
    for (int w = 0; w < kWriters; ++w) {
        writers.emplace_back([&, w] {
            for (int i = 0; i < kEach; ++i) {
                const std::vector<std::string> scope{NumberedScope(w * kEach + i)};
                std::string error;
                const auto started = std::chrono::steady_clock::now();
                const MarkResult result =
                    w % 2 ? MarkSaveIntegrity(user, {"CUSA1000" + std::to_string(w), "SAVEDATA0" + std::to_string(i % 10)}, kCheat, &error)
                          : MarkIntegrityScopes(user, kUsa, scope, kCheat, &error);
                if (result != MarkResult::kFailed) continue;
                if (!failed[w]++)
                    first_failure[w] = std::string(w % 2 ? "MarkSaveIntegrity" : "MarkIntegrityScopes") + " #" + std::to_string(i) + " after " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()) +
                                       " ms: " + error;
            }
        });
    }
    for (std::thread& writer : writers) writer.join();
    for (int w = 0; w < kWriters; ++w)
        if (failed[w]) std::fprintf(stderr, "writer %d: %d failed marks, first: %s\n", w, failed[w], first_failure[w].c_str());
    CHECK(std::ranges::all_of(failed, [](int n) { return n == 0; }));
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user));
    CHECK(store.Load());
    int scoped = 0;
    for (int w = 0; w < kWriters; w += 2)
        for (int i = 0; i < kEach; ++i) scoped += store.ScopeFlags(kUsa, NumberedScope(w * kEach + i)) == kCheat;
    CHECK(scoped == (kWriters / 2) * kEach);
    int wide = 0;
    for (int w = 1; w < kWriters; w += 2)
        for (int i = 0; i < 10; ++i) wide += store.Flags({"CUSA1000" + std::to_string(w), "SAVEDATA0" + std::to_string(i)}) == kCheat;
    CHECK(wide == (kWriters / 2) * 10);

    const fs::path rollback = root / "rollback";
    fs::remove_all(rollback);
    const std::string fighter = NumberedScope(1), wizard = NumberedScope(2);
    CHECK(MarkIntegrityScopes(rollback, kUsa, std::vector<std::string>{wizard}, kEditor) == MarkResult::kMarked);
    std::vector<AddedMark> added;
    CHECK(MarkIntegrityScopes(rollback, kUsa, std::vector<std::string>{fighter, wizard}, kEditor, nullptr, &added) ==
          MarkResult::kMarked);
    CHECK((added == std::vector<AddedMark>{{fighter, kEditor}}));
    // The game marks a cheat on the Fighter and the shared scope before the Editor's Apply fails.
    CHECK(MarkIntegrityScopes(rollback, kUsa, std::vector<std::string>{fighter, std::string(kSharedScope)}, kCheat) ==
          MarkResult::kMarked);
    CHECK(UnmarkIntegrityScopes(rollback, kUsa, added));
    CharacterIntegrityStore after(CharacterIntegrityStorePath(rollback));
    CHECK(after.Load() && after.ScopeFlags(kUsa, fighter) == kCheat && after.ScopeFlags(kUsa, wizard) == kEditor &&
          after.ScopeFlags(kUsa, kSharedScope) == kCheat);
    CHECK(UnmarkIntegrityScopes(rollback, kUsa, {}));
    TestBusyStoreKeepsItsFlags(root);
}

void TestSaveWideMigration(const fs::path& root) {
    const SaveModel model = SaveModel::FromBytes(MakeTwoCharacterSave());
    const std::string fighter = ScopeOf(model, 0, 0), wizard = ScopeOf(model, 0, 1);

    CharacterIntegrityStore store(root / "migrate.dat");
    store.Mark(kUsa, kEditor);
    CHECK(store.ScopeIntegrity(kUsa, fighter) == -1 && store.ScopeIntegrity(kUsa, kSharedScope) == -1);
    const std::vector<std::string> edited{wizard};
    CHECK(store.MigrateSaveWide(kUsa, edited) && !store.MigrateSaveWide(kUsa, edited));
    CHECK(store.entries().empty() && store.Flags(kUsa) == kEditor && store.scoped().size() == 2);
    // Evidence names the Wizard; the Fighter, with none, is clean; the old mark stays on the shared scope.
    CHECK(store.ScopeIntegrity(kUsa, wizard) == int(kEditor) && store.ScopeIntegrity(kUsa, fighter) == 0);
    CHECK(store.ScopeFlags(kUsa, kSharedScope) == (kEditor | kIntegrityUnattributed));
    CHECK(store.ScopeIntegrity(kUsa, kSharedScope) == int(kEditor));
    CHECK(store.ScopeIntegrity(kUsa, std::string(32, 'f')) == 0);
    CharacterIntegrityStore reread(root / "migrate.dat");
    CHECK(reread.Parse(store.Serialize()) && reread.scoped() == store.scoped() && reread.Serialize() == store.Serialize());
    std::vector<uint8_t> newer = store.Serialize();
    newer[4] = 5;
    CHECK(!reread.Parse(newer));

    // A file an earlier build migrated: characters without evidence carry only the unattributed bit, which is history.
    CharacterIntegrityStore earlier(root / "earlier.dat");
    earlier.MarkScope(kUsa, fighter, kIntegrityUnattributed);
    earlier.MarkScope(kUsa, wizard, kEditor);
    earlier.MarkScope(kUsa, kSharedScope, kEditor | kIntegrityUnattributed);
    CHECK(earlier.ScopeIntegrity(kUsa, fighter) == 0 && earlier.ScopeIntegrity(kUsa, wizard) == int(kEditor));

    // A cheat whose character could not be resolved: every character without marks of its own is unknown.
    earlier.MarkScope(kUsa, kSharedScope, kCheat | kIntegrityUnresolved);
    CHECK(earlier.ScopeIntegrity(kUsa, fighter) == -1 && earlier.ScopeIntegrity(kUsa, wizard) == int(kEditor));
    CHECK(earlier.ScopeIntegrity(kUsa, kSharedScope) == int(kCheat | kEditor));

    CHECK(MergeCharacterIntegrity(0, 0) == 0 && MergeCharacterIntegrity(-1, 0) == -1 && MergeCharacterIntegrity(0, -1) == -1);
    CHECK(MergeCharacterIntegrity(-1, 2) == 2 && MergeCharacterIntegrity(2, -1) == 2 && MergeCharacterIntegrity(1, 2) == 3);
    CHECK(MergeCharacterIntegrity(0, 1) == 1);

    // A save-wide mark from before characters were named, with character_overrides.dat naming the Fighter: the Fighter is
    // edited, the Wizard clean.
    const fs::path user = TwoCharacterUser(root, "migrate_user");
    CharacterOverrideStore overrides(CharacterOverrideStorePath(user));
    CharacterOverride entry;
    entry.Set(CHARACTER_OVERRIDE_MAX_HP, 4000);
    for (size_t i = 0; i < entry.identity.size(); ++i) entry.identity[i] = uint8_t(0x21 + i);
    overrides.Set({kUsa.title_id, kUsa.save_dir, 0, 0, CharacterClass::kFighter}, entry);
    CHECK(overrides.Save());
    CHECK(MarkSaveIntegrity(user, kUsa, kEditor) == MarkResult::kMarked);
    CHECK(CharacterIntegrity(user, fighter) == int(kEditor) && CharacterIntegrity(user, wizard) == 0);
    CharacterIntegrityStore migrated(CharacterIntegrityStorePath(user));
    CHECK(migrated.Load() && migrated.entries().empty() && migrated.scoped().size() == 2);
    const std::vector<uint8_t> once = ReadFile(CharacterIntegrityStorePath(user));
    CHECK(CharacterIntegrity(user, wizard) == 0 && ReadFile(CharacterIntegrityStorePath(user)) == once);

    // The same save copied to another title with its own unexplained mark: the copy's own characters stay unknown, but
    // the Fighter's integrity is that of every proven copy, so the edit is never hidden. The Wizard stays clean in the
    // container whose evidence names the Fighter, and unknown in the copy whose mark names nobody.
    const SaveKey hk{"CUSA10209", "SAVEDATA00"};
    WriteFile(SaveFile(user, hk), MakeTwoCharacterSave());
    CHECK(MarkSaveIntegrity(user, hk, kEditor) == MarkResult::kMarked);
    const auto copy_integrity = [&](const std::string& id) {
        return dcp_character_integrity(user.string().c_str(), hk.title_id.c_str(), hk.save_dir.c_str(), id.c_str());
    };
    CHECK(copy_integrity(fighter) == int(kEditor) && copy_integrity(wizard) == -1);
    const std::vector<DiscoveredSave> all = DiscoverSaves(user, "");
    CharacterIntegrityReader reader(user, all);
    CHECK(reader.Scope(hk, fighter) == -1 && reader.Character(hk, fighter) == int(kEditor) &&
          reader.Character(hk, wizard) == -1);
    CHECK(reader.Character(hk, std::string(32, 'e')) == -1);

    // A store that cannot be read is unknown for every character, clean or not.
    const fs::path broken = TwoCharacterUser(root, "broken_user");
    WriteFile(CharacterIntegrityStorePath(broken), {'D', 'C', 'P', 'I', 9, 0, 0, 0});
    CHECK(CharacterIntegrity(broken, fighter) == -1 && CharacterIntegrity(broken, wizard) == -1);
}

// Two independent characters of one account can share the game's identity bytes and name. Their containers do not hold
// the same characters, so one's mark never classifies the other; a real copy still shares the mark.
void TestIdentityCollisions(const fs::path& root) {
    const fs::path user = root / "identity_collision";
    fs::remove_all(user);
    const SaveKey other{"CUSA10209", "SAVEDATA00"};
    const std::string hero = ScopeOf(SaveModel::FromBytes(MakeTwoCharacterSave()), 0, 0);
    const auto integrity = [&](const SaveKey& key) {
        return dcp_character_integrity(user.string().c_str(), key.title_id.c_str(), key.save_dir.c_str(), hero.c_str());
    };
    WriteFile(SaveFile(user, kUsa), MakeTwoCharacterSave());
    WriteFile(SaveFile(user, other), MakeSave()); // the same HERO bytes, another roster
    CHECK(MarkIntegrityScopes(user, kUsa, std::vector<std::string>{hero}, kCheat) == MarkResult::kMarked);
    CHECK(integrity(kUsa) == int(kCheat));
    CHECK(integrity(other) == 0);

    const auto before_copy = OpenEdit(user, other);
    const auto copy = MakeTwoCharacterSave();
    CHECK(character_sync::PrepareReplacement(user, before_copy.save(), copy));
    WriteFile(SaveFile(user, other), copy);
    CHECK(integrity(other) == int(kCheat));
}

// The Fighter and Wizard of MakeTwoCharacterSave, an Elf and an Amazon: four characters of DATA slot 1.
std::vector<uint8_t> MakeFourCharacterSave() {
    std::vector<uint8_t> bytes = MakeTwoCharacterSave();
    const auto add = [&](int index, CharacterClass klass, uint8_t seed, const char* name) {
        const size_t base = RecordBase(0, index);
        std::memset(bytes.data() + base, 0, kCharacterStride);
        PutU16(bytes, base + kCharHpCurrent, 250);
        PutU16(bytes, base + kCharHpMax, 250);
        bytes[base + kCharLevel] = 6;
        bytes[base + kCharClass] = uint8_t(klass);
        for (size_t i = 0; i < kCharIdentityBytes; ++i) bytes[base + kCharIdentity + i] = uint8_t(seed + i);
        std::memcpy(bytes.data() + base + kCharName, name, 4);
        std::memcpy(bytes.data() + base + kCharNameSecond, name, 4);
    };
    add(2, CharacterClass::kElf, 0x71, "ARCH");
    add(3, CharacterClass::kAmazon, 0x91, "ANNA");
    PutU32(bytes, 0, SaveCrc32(bytes));
    return bytes;
}

// The game writes SAVE0.DAT in place: the same file, new bytes.
void PlayInPlace(const fs::path& user, const std::function<void(std::vector<uint8_t>&)>& play) {
    std::vector<uint8_t> bytes = ReadFile(SaveFile(user, kUsa));
    play(bytes);
    PutU32(bytes, 0, SaveCrc32(bytes));
    std::fstream out(SaveFile(user, kUsa), std::ios::binary | std::ios::in | std::ios::out);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

std::string PublishedAt(const fs::path& user, int slot, int index) {
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user, "");
    const character_sync::CharacterIds ids(user, saves);
    for (const DiscoveredSave& save : saves) {
        if (save.title_id != kUsa.title_id || save.dir_name != kUsa.save_dir) continue;
        const CharacterView* view = save.model.Character(slot, index);
        return view && view->present ? ids.Published(save, *view) : std::string();
    }
    return {};
}

// Each id's integrity as the Leaderboards sync sends it; -2 when the snapshot does not hold the id.
std::vector<int> Synced(const fs::path& user, const std::vector<std::string>& ids) {
    const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(user);
    CHECK(snapshot.complete);
    std::vector<int> out;
    for (const std::string& id : ids) {
        const auto it = std::ranges::find(snapshot.characters, id, &character_sync::Character::id);
        out.push_back(it == snapshot.characters.end() ? -2 : it->integrity);
    }
    return out;
}

std::string IntegrityLine(const fs::path& user) {
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user, "");
    CharacterIntegrityReader reader(user, saves);
    const character_sync::Snapshot snapshot = character_sync::SnapshotOf(saves, [&](std::string_view title, std::string_view dir,
                                                                                      std::string_view scope) {
        const SaveKey key{std::string(title), std::string(dir)};
        return scope == kSharedScope ? reader.Scope(key, scope) : reader.Character(key, scope);
    }, reader.Ids());
    std::vector<IntegrityUnknown> reasons;
    for (const character_sync::Character& c : snapshot.characters) {
        IntegrityUnknown why = IntegrityUnknown::kNone;
        reader.Character(kUsa, c.id, &why);
        reasons.push_back(why);
    }
    return DescribeCharacterIntegrity(snapshot.characters, reasons, reader.StoreErrors());
}

// DCP-65HD6C: a Clean, a Cheat and an Edited character with a fourth one, all in one save. Each keeps its own integrity
// through restarts, gameplay and a DATA slot copied by the game; a cheat on a character whose game identity now repeats
// leaves only the characters sharing it unknown, never the whole save.
void TestFourCharactersKeepTheirIntegrity(const fs::path& root) {
    const fs::path user = root / "dcp65hd6c";
    fs::remove_all(user);
    WriteFile(SaveFile(user, kUsa), MakeFourCharacterSave());
    const SaveModel model = SaveModel::FromBytes(MakeFourCharacterSave());
    const std::string hero_native = ScopeOf(model, 0, 0), mage_native = ScopeOf(model, 0, 1);
    const std::vector<std::string> ids{PublishedAt(user, 0, 0), PublishedAt(user, 0, 1), PublishedAt(user, 0, 2),
                                       PublishedAt(user, 0, 3)};
    CHECK(std::ranges::all_of(ids, [](const std::string& id) { return character_sync::PublishedId(id); }));
    CHECK(std::set<std::string>(ids.begin(), ids.end()).size() == 4);

    const char* hero_cheat[] = {hero_native.c_str()};
    CHECK(dcp_character_integrity_mark(user.string().c_str(), "CUSA10454", "SAVEDATA00", hero_cheat, 1, kCheat) == 1);
    SaveEdit edit = OpenEdit(user);
    CHECK(edit.working().SetLevel(0, 2, 30));
    CHECK(Apply(user, edit).ok());
    const std::vector<int> individual{int(kCheat), 0, int(kEditor), 0};
    CHECK(Synced(user, ids) == individual);
    CHECK(Synced(user, ids) == individual);

    // Levels and HP: every character keeps its id and integrity.
    PlayInPlace(user, [](std::vector<uint8_t>& b) {
        b[RecordBase(0, 0) + kCharLevel] = 20;
        b[RecordBase(0, 1) + kCharLevel] = 25;
        PutU16(b, RecordBase(0, 3) + kCharHpCurrent, 90);
    });
    CHECK(PublishedAt(user, 0, 0) == ids[0] && PublishedAt(user, 0, 1) == ids[1] && PublishedAt(user, 0, 3) == ids[3]);
    CHECK(Synced(user, ids) == individual);

    // The game copies DATA slot 1 to DATA slot 2: the originals keep their ids; the copies are new characters.
    const size_t copied = RecordBase(0, 4) + 0xD0 - RecordBase(0, 0);
    PlayInPlace(user, [&](std::vector<uint8_t>& b) {
        std::memmove(b.data() + RecordBase(1, 0), b.data() + RecordBase(0, 0), copied);
    });
    for (int index = 0; index < 4; ++index) CHECK(PublishedAt(user, 0, index) == ids[index]);
    std::vector<std::string> copies;
    for (int index = 0; index < 4; ++index) copies.push_back(PublishedAt(user, 1, index));
    CHECK(std::ranges::none_of(copies, [&](const std::string& id) { return std::ranges::find(ids, id) != ids.end(); }));
    CHECK(Synced(user, ids) == individual);
    // A copy of a marked character cannot be told from it: unknown, never clean.
    CHECK((Synced(user, copies) == std::vector<int>{-1, 0, -1, 0}));

    // Both copies of the Fighter played between two reads: each still matches its own DATA slot.
    PlayInPlace(user, [](std::vector<uint8_t>& b) {
        b[RecordBase(0, 0) + kCharLevel] = 21;
        b[RecordBase(1, 0) + kCharLevel] = 22;
    });
    CHECK(PublishedAt(user, 0, 0) == ids[0] && PublishedAt(user, 1, 0) == copies[0]);
    CHECK(Synced(user, ids) == individual);

    // The Amazon's copy is deleted: it leaves the snapshot, nobody else changes.
    PlayInPlace(user, [](std::vector<uint8_t>& b) {
        PutU32(b, RecordBase(1, 3), kEmptyRecordFill);
        b[RecordBase(1, 3) + kCharName] = 0;
    });
    for (int index = 0; index < 3; ++index) CHECK(PublishedAt(user, 1, index) == copies[index]);
    CHECK(Synced(user, ids) == individual);
    CHECK((Synced(user, copies) == std::vector<int>{-1, 0, -1, -2}));

    // A cheat on the Wizard, whose game identity both DATA slots now hold: the two Wizards are unknown, every other
    // character keeps its integrity, and the save still records the cheat.
    const char* mage_cheat[] = {mage_native.c_str()};
    CHECK(dcp_character_integrity_mark(user.string().c_str(), "CUSA10454", "SAVEDATA00", mage_cheat, 1, kCheat) == 1);
    CHECK((Synced(user, ids) == std::vector<int>{int(kCheat), -1, int(kEditor), 0}));
    CHECK((Synced(user, copies) == std::vector<int>{-1, -1, -1, -2}));
    CHECK(SessionIntegrityFlags(user, "CUSA10454", "SAVEDATA00") == int(kCheat | kEditor));
    CHECK(ReadFile(CharacterIntegrityStorePath(user))[4] == 3);
    const std::vector<uint8_t> settled = ReadFile(CharacterIntegrityStorePath(user));
    CHECK(Synced(user, ids) == Synced(user, ids) && ReadFile(CharacterIntegrityStorePath(user)) == settled);
    const std::string line = IntegrityLine(user);
    CHECK(line.find("1 clean, 1 cheats, 1 Editor, 0 cheats and Editor, 4 unknown") != std::string::npos);
    CHECK(line.find("2 cheat on a character with the same game identity") != std::string::npos);
    CHECK(line.find("2 marked character with the same game identity") != std::string::npos);

    // A store an earlier build wrote (version 2) with an unattributed cheat stays unknown for every unmarked character:
    // nothing promotes it to clean.
    CharacterIntegrityStore earlier(CharacterIntegrityStorePath(user));
    CHECK(earlier.Load());
    CharacterIntegrityStore v2(root / "dcp65hd6c-v2.dat");
    for (const ScopedMark& mark : earlier.scoped()) {
        if (!(mark.flags & kIntegrityUnresolved) || mark.scope == kSharedScope) v2.MarkScope(mark.save, mark.scope, mark.flags);
    }
    v2.MarkScope(kUsa, kSharedScope, kCheat | kIntegrityUnresolved);
    CHECK(v2.Serialize()[4] == 2);
    WriteFile(CharacterIntegrityStorePath(user), v2.Serialize());
    CHECK((Synced(user, ids) == std::vector<int>{int(kCheat), -1, int(kEditor), -1}));
    CHECK(IntegrityLine(user).find("unattributed cheat in the save") != std::string::npos);

    // An unreadable store is unknown for everyone and says why; it is never replaced.
    const std::vector<uint8_t> truncated{'D', 'C', 'P', 'I', 2, 0, 0, 0, 9};
    WriteFile(CharacterIntegrityStorePath(user), truncated);
    CHECK((Synced(user, ids) == std::vector<int>{-1, -1, -1, -1}));
    const std::string unreadable = IntegrityLine(user);
    CHECK(unreadable.find("integrity state unreadable") != std::string::npos &&
          unreadable.find("CUSA10454: online_integrity.dat: online integrity file is truncated") != std::string::npos);
    CHECK(ReadFile(CharacterIntegrityStorePath(user)) == truncated);
}


void PutCharacter(std::vector<uint8_t>& bytes, int slot, int index, CharacterClass klass, uint8_t seed, const char* name) {
    const size_t base = RecordBase(slot, index);
    std::memset(bytes.data() + base, 0, kCharacterStride);
    PutU16(bytes, base + kCharHpCurrent, 180);
    PutU16(bytes, base + kCharHpMax, 180);
    bytes[base + kCharLevel] = 3;
    bytes[base + kCharClass] = uint8_t(klass);
    for (size_t i = 0; i < kCharIdentityBytes; ++i) bytes[base + kCharIdentity + i] = uint8_t(seed + i);
    std::memcpy(bytes.data() + base + kCharName, name, 4);
    std::memcpy(bytes.data() + base + kCharNameSecond, name, 4);
}

// The state DCP-N22GTM reported with 2.0.0: four characters, no marks of their own, and the shared scope's cheat whose
// character could not be told, as a version 2 file.
fs::path UnattributedUser(const fs::path& root, const char* name) {
    const fs::path user = root / name;
    fs::remove_all(user);
    WriteFile(SaveFile(user, kUsa), MakeFourCharacterSave());
    CharacterIntegrityStore v2(CharacterIntegrityStorePath(user));
    v2.MarkScope(kUsa, kSharedScope, kCheat | kIntegrityUnresolved);
    CHECK(v2.Serialize()[4] == 2);
    WriteFile(CharacterIntegrityStorePath(user), v2.Serialize());
    return user;
}

std::vector<std::string> FourIds(const fs::path& user) {
    return {PublishedAt(user, 0, 0), PublishedAt(user, 0, 1), PublishedAt(user, 0, 2), PublishedAt(user, 0, 3)};
}

// DCP-N22GTM: an unattributed cheat cannot be given back to the characters the save held, so they stay unknown, but it
// never reaches a character created after it, nor turns a copy of a reached character clean.
void TestUnattributedCheatStaysWithItsCharacters(const fs::path& root) {
    const std::vector<int> unknown(4, -1);
    const fs::path clean = root / "dcpn22gtm_clean";
    fs::remove_all(clean);
    WriteFile(SaveFile(clean, kUsa), MakeFourCharacterSave());
    CHECK((Synced(clean, FourIds(clean)) == std::vector<int>{0, 0, 0, 0}));

    const fs::path user = UnattributedUser(root, "dcpn22gtm");
    const fs::path store = CharacterIntegrityStorePath(user);
    const std::vector<std::string> ids = FourIds(user);
    CHECK(Synced(user, ids) == unknown);
    const std::string line = IntegrityLine(user);
    CHECK(line.find("0 clean, 0 cheats, 0 Editor, 0 cheats and Editor, 4 unknown") != std::string::npos);
    CHECK(line.find("4 unattributed cheat in the save, kept for the characters it may have reached") != std::string::npos);
    CharacterIntegrityStore narrowed(store);
    CHECK(narrowed.Load() && narrowed.ScopeFlags(kUsa, kSharedScope) == (kCheat | kIntegrityUnattributed));
    for (const std::string& id : ids) CHECK(narrowed.ScopeFlags(kUsa, id) == (kIntegrityUnresolved | kIntegrityUnattributed));
    CHECK(narrowed.ScopeIntegrity(kUsa, kSharedScope) == int(kCheat) && ReadFile(store)[4] == 3);
    CHECK(SessionIntegrityFlags(user, "CUSA10454", "SAVEDATA00") == int(kCheat));
    const std::vector<uint8_t> settled = ReadFile(store);
    CHECK(Synced(user, ids) == unknown && Synced(user, ids) == unknown && ReadFile(store) == settled);

    // The player creates a character afterwards: nothing it did is in the old mark.
    PlayInPlace(user, [](std::vector<uint8_t>& b) { PutCharacter(b, 1, 0, CharacterClass::kSorceress, 0xB1, "NEWB"); });
    const std::string created = PublishedAt(user, 1, 0);
    CHECK(character_sync::PublishedId(created) && std::ranges::find(ids, created) == ids.end());
    CHECK((Synced(user, {created}) == std::vector<int>{0}));
    CHECK(Synced(user, ids) == unknown && ReadFile(store) == settled);

    // A copy of a character the mark may have reached cannot be told from it.
    PlayInPlace(user, [](std::vector<uint8_t>& b) {
        std::memmove(b.data() + RecordBase(2, 0), b.data() + RecordBase(0, 3), kCharacterStride + 0xD0);
    });
    const std::string copy = PublishedAt(user, 2, 0);
    CHECK(character_sync::PublishedId(copy) && copy != ids[3]);
    CHECK((Synced(user, {copy, ids[3]}) == std::vector<int>{-1, -1}));

    // A reached character is deleted and its slot reused: the new one is clean, the others keep their state.
    PlayInPlace(user, [](std::vector<uint8_t>& b) { PutCharacter(b, 0, 2, CharacterClass::kDwarf, 0xC1, "DWRF"); });
    const std::string reused = PublishedAt(user, 0, 2);
    CHECK(character_sync::PublishedId(reused) && reused != ids[2]);
    CHECK((Synced(user, {reused, ids[0], ids[1], ids[2], created}) == std::vector<int>{0, -1, -1, -2, 0}));
}

// The mark is narrowed only when every character of the save can be named and the result can be kept.
void TestUnattributedCheatWaitsForEvidence(const fs::path& root) {
    const fs::path lineage = UnattributedUser(root, "dcpn22gtm_lineage");
    WriteFile(lineage / "character_lineage.json", {'{', 'x'});
    const std::vector<uint8_t> untouched = ReadFile(CharacterIntegrityStorePath(lineage));
    const std::string hero = ScopeOf(SaveModel::FromBytes(MakeFourCharacterSave()), 0, 0);
    const std::vector<DiscoveredSave> saves = DiscoverSaves(lineage, "");
    CharacterIntegrityReader reader(lineage, saves);
    CHECK(!reader.Ids().ready() && reader.Scope(kUsa, hero) == -1);
    CHECK(!character_sync::ReadSnapshot(lineage).complete);
    CHECK(ReadFile(CharacterIntegrityStorePath(lineage)) == untouched);

    const fs::path broken = UnattributedUser(root, "dcpn22gtm_broken_save");
    CHECK(FourIds(broken).size() == 4);
    WriteFile(SaveFile(broken, kUsa), std::vector<uint8_t>(64, 0));
    const std::vector<uint8_t> unread = ReadFile(CharacterIntegrityStorePath(broken));
    const std::vector<DiscoveredSave> broken_saves = DiscoverSaves(broken, "");
    CharacterIntegrityReader broken_reader(broken, broken_saves);
    CHECK(broken_reader.Scope(kUsa, kSharedScope) == int(kCheat));
    CHECK(!character_sync::ReadSnapshot(broken).complete);
    CHECK(ReadFile(CharacterIntegrityStorePath(broken)) == unread);

    const fs::path busy = UnattributedUser(root, "dcpn22gtm_busy");
    const fs::path store = CharacterIntegrityStorePath(busy);
    const std::vector<std::string> ids = FourIds(busy);
    const std::vector<uint8_t> before = ReadFile(store);
    std::vector<int> while_busy;
    CHECK(WithCharacterFileLock(store, [&] {
        while_busy = Synced(busy, ids);
        return true;
    }));
    CHECK(while_busy == std::vector<int>(4, -1) && ReadFile(store) == before);
    CHECK(Synced(busy, ids) == std::vector<int>(4, -1) && ReadFile(store)[4] == 3);
}

// A cheat whose character is not in the saved file yet is kept under its game identity: the four saved characters stay
// clean and the new one is a cheat character once the game saves it.
void TestUnplacedCheatNamesItsCharacter(const fs::path& root) {
    const fs::path user = root / "dcpn22gtm_unplaced";
    fs::remove_all(user);
    WriteFile(SaveFile(user, kUsa), MakeFourCharacterSave());
    const std::vector<std::string> ids = FourIds(user);
    std::vector<uint8_t> later = MakeFourCharacterSave();
    PutCharacter(later, 1, 0, CharacterClass::kSorceress, 0xB1, "NEWB");
    PutU32(later, 0, SaveCrc32(later));
    const std::string newcomer = ScopeOf(SaveModel::FromBytes(later), 1, 0);
    const char* cheat[] = {newcomer.c_str()};
    CHECK(dcp_character_integrity_mark(user.string().c_str(), "CUSA10454", "SAVEDATA00", cheat, 1, kCheat) == 1);
    CHECK((Synced(user, ids) == std::vector<int>{0, 0, 0, 0}));
    CHECK(IntegrityLine(user).find("4 clean, 0 cheats, 0 Editor, 0 cheats and Editor, 0 unknown") != std::string::npos);
    CHECK(SessionIntegrityFlags(user, "CUSA10454", "SAVEDATA00") == int(kCheat));

    PlayInPlace(user, [](std::vector<uint8_t>& b) { PutCharacter(b, 1, 0, CharacterClass::kSorceress, 0xB1, "NEWB"); });
    const std::string saved = PublishedAt(user, 1, 0);
    CHECK((Synced(user, {saved, ids[0], ids[1], ids[2], ids[3]}) == std::vector<int>{int(kCheat), 0, 0, 0, 0}));
    // Copied into another DATA slot, the identity names two characters: both unknown, never clean.
    PlayInPlace(user, [](std::vector<uint8_t>& b) {
        std::memmove(b.data() + RecordBase(2, 0), b.data() + RecordBase(1, 0), kCharacterStride + 0xD0);
    });
    CHECK((Synced(user, {saved, PublishedAt(user, 2, 0), ids[0]}) == std::vector<int>{-1, -1, 0}));
}

// A cheat the game could not attribute while it ran stays save-wide until the game writes the save, since the character
// may not be in the file yet; then it covers only the characters the save holds.
void TestAwaitingCheatSettlesAfterSave(const fs::path& root) {
    const fs::path user = root / "dcpn22gtm_awaiting";
    fs::remove_all(user);
    WriteFile(SaveFile(user, kUsa), MakeFourCharacterSave());
    const fs::path store = CharacterIntegrityStorePath(user);
    const std::vector<std::string> ids = FourIds(user);
    const std::string dir = user.string();
    CHECK(dcp_character_integrity_settle(dir.c_str(), "CUSA10454", "SAVEDATA00") == 1 && !fs::exists(store));
    const char* shared[] = {"shared"};
    CHECK(dcp_character_integrity_mark(dir.c_str(), "CUSA10454", "SAVEDATA00", shared, 1, kCheat | kIntegrityUnresolved) == 1);
    CHECK(ReadFile(store)[4] == 4);
    CHECK(Synced(user, ids) == std::vector<int>(4, -1));
    CHECK(IntegrityLine(user).find("4 unattributed cheat in the save until the game saves") != std::string::npos);

    PlayInPlace(user, [](std::vector<uint8_t>& b) { PutCharacter(b, 1, 0, CharacterClass::kSorceress, 0xB1, "NEWB"); });
    const std::string unsaved = PublishedAt(user, 1, 0);
    CHECK((Synced(user, {unsaved}) == std::vector<int>{-1}));
    CharacterIntegrityStore waiting(store);
    CHECK(waiting.Load() && (waiting.ScopeFlags(kUsa, kSharedScope) & kIntegrityAwaitingSave));

    CHECK(dcp_character_integrity_settle(dir.c_str(), "CUSA10454", "SAVEDATA00") == 1);
    CharacterIntegrityStore settled(store);
    CHECK(settled.Load() && settled.ScopeFlags(kUsa, kSharedScope) == (kCheat | kIntegrityUnattributed) && ReadFile(store)[4] == 3);
    CHECK((Synced(user, {ids[0], ids[1], ids[2], ids[3], unsaved}) == std::vector<int>(5, -1)));
    const std::vector<uint8_t> once = ReadFile(store);
    CHECK(dcp_character_integrity_settle(dir.c_str(), "CUSA10454", "SAVEDATA00") == 1 && ReadFile(store) == once);

    PlayInPlace(user, [](std::vector<uint8_t>& b) { PutCharacter(b, 2, 0, CharacterClass::kWizard, 0xD1, "LATE"); });
    CHECK((Synced(user, {PublishedAt(user, 2, 0)}) == std::vector<int>{0}));
}

// DCP-5C97NY: out of commit, the integrity refresh thread's save read threw std::bad_alloc through
// dcp_session_integrity_flags into the C runtime and ended the game. A bridge returns its failure value instead, leaves
// the store as it was, and reads normally once memory is back; an uncaught exception is reported with its type.
void TestAllocationFailureStaysInBridge(const fs::path& root) {
    const fs::path user = root / "dcp5c97ny";
    fs::remove_all(user);
    WriteFile(SaveFile(user, kUsa), MakeFourCharacterSave());
    const std::string dir = user.string();
    const std::vector<std::string> ids = FourIds(user);
    const char* shared[] = {"shared"};
    CHECK(dcp_character_integrity_mark(dir.c_str(), "CUSA10454", "SAVEDATA00", shared, 1, kCheat | kIntegrityUnresolved) == 1);
    const fs::path store = CharacterIntegrityStorePath(user);
    const std::vector<uint8_t> stored = ReadFile(store);
    const int session = dcp_session_integrity_flags(dir.c_str(), "CUSA10454", "SAVEDATA00");
    const int character = dcp_character_integrity(dir.c_str(), "CUSA10454", "SAVEDATA00", ids[0].c_str());

    int escaped = 0;
    const auto starved = [&](const std::function<int()>& call) {
        g_failing_allocation.store(kSaveFileSize / 2);
        int result = -100;
        try {
            result = call();
        } catch (const std::bad_alloc&) {
            ++escaped;
        }
        g_failing_allocation.store(0);
        return result;
    };
    CHECK(starved([&] { return dcp_session_integrity_flags(dir.c_str(), "CUSA10454", "SAVEDATA00"); }) == -1);
    CHECK(starved([&] { return dcp_session_integrity_flags(dir.c_str(), "CUSA10454", nullptr); }) == -1);
    CHECK(starved([&] { return dcp_character_integrity(dir.c_str(), "CUSA10454", "SAVEDATA00", ids[0].c_str()); }) == -1);
    CHECK(starved([&] { return dcp_character_integrity_mark(dir.c_str(), "CUSA10454", "SAVEDATA00", shared, 1, kCheat); }) == 0);
    CHECK(starved([&] { return dcp_character_integrity_settle(dir.c_str(), "CUSA10454", "SAVEDATA00"); }) == 0);
    CHECK(escaped == 0);
    CHECK(ReadFile(store) == stored);

    CHECK(dcp_session_integrity_flags(dir.c_str(), "CUSA10454", "SAVEDATA00") == session);
    CHECK(dcp_character_integrity(dir.c_str(), "CUSA10454", "SAVEDATA00", ids[0].c_str()) == character);
    CHECK(dcp_character_integrity_settle(dir.c_str(), "CUSA10454", "SAVEDATA00") == 1);
#ifdef _WIN32
    char type[128] = {};
    CHECK(CaptureThrownTypeName([] { throw std::bad_alloc(); }, type, sizeof(type)) &&
          std::strcmp(type, typeid(std::bad_alloc).name()) == 0);
    CHECK(CaptureThrownTypeName([] { throw std::runtime_error("integrity"); }, type, sizeof(type)) &&
          std::strcmp(type, typeid(std::runtime_error).name()) == 0);
#endif
}

int main() {
    const fs::path root = fs::temp_directory_path() / "dcp_character_integrity_tests";
    fs::remove_all(root);
    fs::create_directories(root);
    struct Group {
        const char* name;
        void (*run)(const fs::path&);
    };
    const Group groups[] = {
        {"integrity-format", [](const fs::path& r) { TestFormat(r); TestVersionsAndCorruption(r); TestPersistence(r); }},
        {"integrity-bits", [](const fs::path& r) { TestAccumulationAndIsolation(r); TestReplacedSaveKeepsMark(r); }},
        {"integrity-editor", [](const fs::path& r) { TestClassification(); TestEditorApply(r); }},
        {"integrity-backfill", [](const fs::path& r) { TestOverrideBackfill(r); }},
        {"integrity-appearance", TestAppearanceNeverMarks},
        {"integrity-hello", TestHello},
        {"integrity-characters", [](const fs::path& r) { TestCharacterScopes(r); TestSaveWideMigration(r); TestIdentityCollisions(r); }},
        {"integrity-concurrency", TestConcurrentWriters},
        {"integrity-dcp-65hd6c", TestFourCharactersKeepTheirIntegrity},
        {"integrity-dcp-n22gtm", [](const fs::path& r) {
             TestUnattributedCheatStaysWithItsCharacters(r);
             TestUnattributedCheatWaitsForEvidence(r);
             TestUnplacedCheatNamesItsCharacter(r);
             TestAwaitingCheatSettlesAfterSave(r);
         }},
        {"integrity-dcp-5c97ny", TestAllocationFailureStaysInBridge},
    };
    for (const Group& group : groups) {
        const int before = g_failures;
        group.run(root);
        std::printf("GROUP|%s|%s\n", group.name, g_failures == before ? "PASS" : "FAIL");
    }
    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
