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
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>

#include <unistd.h>

#include "boss_battle_telemetry_sender.h"
#include "boss_trace.h"
#include "appearance_custom.h"
#include "game_profile.h"
#include "hp_override.h"
#include "net/json.h"
#include "net/identity.h"
#include "net/lobby_link.h"
#include "save_data.h"
#include "save_discovery.h"
#include "save_edit.h"
#include "character_integrity.h"
#include "combat_records.h"
#include "incident_report.h"
#include "private_temp.h"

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

bool Check(bool ok, const char* expr, int line) {
    ++g_checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
    return ok;
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)
// `detail` is only evaluated, and printed, when the check fails.
#define CHECK_DETAIL(expr, detail) \
    do { \
        if (!CHECK(expr)) std::fprintf(stderr, "%s\n", std::string(detail).c_str()); \
    } while (0)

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
    newer[4] = 6;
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
        others += name != "online_integrity.dat" && name != "online_integrity.dat.lock" && name != "online_integrity.dat.last";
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
    newer[4] = 6;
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

    // The same save copied to another title with its own unexplained mark, which names nobody: its characters are
    // eligible, but the Fighter's integrity is that of every proven copy, so the edit is never hidden.
    const SaveKey hk{"CUSA10209", "SAVEDATA00"};
    WriteFile(SaveFile(user, hk), MakeTwoCharacterSave());
    CHECK(MarkSaveIntegrity(user, hk, kEditor) == MarkResult::kMarked);
    const auto copy_integrity = [&](const std::string& id) {
        return dcp_character_integrity(user.string().c_str(), hk.title_id.c_str(), hk.save_dir.c_str(), id.c_str());
    };
    CHECK(copy_integrity(fighter) == int(kEditor) && copy_integrity(wizard) == 0);
    const std::vector<DiscoveredSave> all = DiscoverSaves(user, "");
    CharacterIntegrityReader reader(user, all);
    CHECK(reader.Scope(hk, fighter) == 0 && reader.Character(hk, fighter) == int(kEditor) &&
          reader.Character(hk, wizard) == 0 && reader.Scope(hk, kSharedScope) == int(kEditor));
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

// What the Editor and the Saves page show for each character of one DATA slot.
std::vector<int> ShownAt(const fs::path& user, int slot, const SaveKey& key = kUsa) {
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user, "");
    CharacterIntegrityReader reader(user, saves);
    std::vector<int> out;
    for (const DiscoveredSave& save : saves) {
        if (save.title_id != key.title_id || save.dir_name != key.save_dir) continue;
        for (const CharacterState& state : reader.CharactersOf(save))
            if (state.record_offset / kDataSlotStride == size_t(slot)) out.push_back(state.integrity);
    }
    return out;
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

// The store as the build that wrote this file version left the same marks.
void StampStoreVersion(const fs::path& user, uint8_t version) {
    std::vector<uint8_t> bytes = ReadFile(CharacterIntegrityStorePath(user));
    bytes[4] = version;
    WriteFile(CharacterIntegrityStorePath(user), bytes);
    fs::remove(CharacterIntegrityStore(CharacterIntegrityStorePath(user)).WitnessPath());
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
// through restarts, gameplay and a DATA slot copied by the game, and its copy has the same integrity.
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

    // The game copies DATA slot 1 to DATA slot 2: every record has its own id, and each copy is its original's character.
    const size_t copied = RecordBase(0, 4) + 0xD0 - RecordBase(0, 0);
    PlayInPlace(user, [&](std::vector<uint8_t>& b) {
        std::memmove(b.data() + RecordBase(1, 0), b.data() + RecordBase(0, 0), copied);
    });
    for (int index = 0; index < 4; ++index) CHECK(PublishedAt(user, 0, index) == ids[index]);
    std::vector<std::string> copies;
    for (int index = 0; index < 4; ++index) copies.push_back(PublishedAt(user, 1, index));
    CHECK(std::ranges::none_of(copies, [&](const std::string& id) { return std::ranges::find(ids, id) != ids.end(); }));
    CHECK(Synced(user, ids) == individual);
    CHECK(ShownAt(user, 0) == individual && ShownAt(user, 1) == individual);
    CHECK(Synced(user, copies) == std::vector<int>(4, -2));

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
    CHECK((ShownAt(user, 1) == std::vector<int>{int(kCheat), 0, int(kEditor)}));

    // A cheat on the Wizard both DATA slots hold marks that one character, and nobody else.
    const char* mage_cheat[] = {mage_native.c_str()};
    CHECK(dcp_character_integrity_mark(user.string().c_str(), "CUSA10454", "SAVEDATA00", mage_cheat, 1, kCheat) == 1);
    CHECK((Synced(user, ids) == std::vector<int>{int(kCheat), int(kCheat), int(kEditor), 0}));
    CHECK((ShownAt(user, 1) == std::vector<int>{int(kCheat), int(kCheat), int(kEditor)}));
    CHECK(SessionIntegrityFlags(user, "CUSA10454", "SAVEDATA00") == int(kCheat | kEditor));
    CHECK(ReadFile(CharacterIntegrityStorePath(user))[4] == 2);
    const std::vector<uint8_t> settled = ReadFile(CharacterIntegrityStorePath(user));
    CHECK(Synced(user, ids) == Synced(user, ids) && ReadFile(CharacterIntegrityStorePath(user)) == settled);
    const std::string line = IntegrityLine(user);
    CHECK(line.find("1 clean, 2 cheats, 1 Editor, 0 cheats and Editor, 0 unknown") != std::string::npos);

    // An unattributed cheat of this build is unknown for every unmarked character; from an earlier build it is history.
    CharacterIntegrityStore earlier(CharacterIntegrityStorePath(user));
    CHECK(earlier.Load());
    CharacterIntegrityStore unattributed(CharacterIntegrityStorePath(user));
    for (const ScopedMark& mark : earlier.scoped()) {
        if (!(mark.flags & kIntegrityUnresolved) || mark.scope == kSharedScope) unattributed.MarkScope(mark.save, mark.scope, mark.flags);
    }
    unattributed.MarkScope(kUsa, kSharedScope, kCheat | kIntegrityUnresolved);
    CHECK(unattributed.Save() && ReadFile(unattributed.path())[4] == 5);
    CHECK((Synced(user, ids) == std::vector<int>{int(kCheat), int(kCheat), int(kEditor), -1}));
    CHECK(IntegrityLine(user).find("unattributed cheat in the save") != std::string::npos);
    CHECK(unattributed.Save());
    StampStoreVersion(user, 2);
    CHECK((Synced(user, ids) == std::vector<int>{int(kCheat), int(kCheat), int(kEditor), 0}));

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

// The marks DCP-N22GTM reported, as this build records them: four characters, no marks of their own, and the shared
// scope's cheat whose character could not be told.
fs::path UnattributedUser(const fs::path& root, const char* name) {
    const fs::path user = root / name;
    fs::remove_all(user);
    WriteFile(SaveFile(user, kUsa), MakeFourCharacterSave());
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user));
    store.MarkScope(kUsa, kSharedScope, kCheat | kIntegrityUnresolved);
    CHECK(store.Save() && ReadFile(store.path())[4] == 5);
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
    CHECK(narrowed.ScopeIntegrity(kUsa, kSharedScope) == int(kCheat) && ReadFile(store)[4] == 5);
    CHECK(SessionIntegrityFlags(user, "CUSA10454", "SAVEDATA00") == int(kCheat));
    const std::vector<uint8_t> settled = ReadFile(store);
    CHECK(Synced(user, ids) == unknown && Synced(user, ids) == unknown && ReadFile(store) == settled);

    // The player creates a character afterwards: nothing it did is in the old mark.
    PlayInPlace(user, [](std::vector<uint8_t>& b) { PutCharacter(b, 1, 0, CharacterClass::kSorceress, 0xB1, "NEWB"); });
    const std::string created = PublishedAt(user, 1, 0);
    CHECK(character_sync::PublishedId(created) && std::ranges::find(ids, created) == ids.end());
    CHECK((Synced(user, {created}) == std::vector<int>{0}));
    CHECK(Synced(user, ids) == unknown && ReadFile(store) == settled);

    // A copy of a character the mark may have reached is that character: unknown, and not a fifth one.
    PlayInPlace(user, [](std::vector<uint8_t>& b) {
        std::memmove(b.data() + RecordBase(2, 0), b.data() + RecordBase(0, 3), kCharacterStride + 0xD0);
    });
    const std::string copy = PublishedAt(user, 2, 0);
    CHECK(character_sync::PublishedId(copy) && copy != ids[3]);
    CHECK((Synced(user, {copy, ids[3]}) == std::vector<int>{-2, -1}) && ShownAt(user, 2) == std::vector<int>{-1});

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
    CHECK(Synced(busy, ids) == std::vector<int>(4, -1) && ReadFile(store) != before);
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
    // Copied into another DATA slot it is the same character: the cheat stays, and no one else is reached.
    PlayInPlace(user, [](std::vector<uint8_t>& b) {
        std::memmove(b.data() + RecordBase(2, 0), b.data() + RecordBase(1, 0), kCharacterStride + 0xD0);
    });
    CHECK((Synced(user, {saved, ids[0]}) == std::vector<int>{int(kCheat), 0}));
    CHECK(ShownAt(user, 1) == std::vector<int>{int(kCheat)} && ShownAt(user, 2) == std::vector<int>{int(kCheat)});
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
    CHECK(ReadFile(store)[4] == 5);
    CHECK(Synced(user, ids) == std::vector<int>(4, -1));
    CHECK(IntegrityLine(user).find("4 unattributed cheat in the save until the game saves") != std::string::npos);

    PlayInPlace(user, [](std::vector<uint8_t>& b) { PutCharacter(b, 1, 0, CharacterClass::kSorceress, 0xB1, "NEWB"); });
    const std::string unsaved = PublishedAt(user, 1, 0);
    CHECK((Synced(user, {unsaved}) == std::vector<int>{-1}));
    CharacterIntegrityStore waiting(store);
    CHECK(waiting.Load() && (waiting.ScopeFlags(kUsa, kSharedScope) & kIntegrityAwaitingSave));

    CHECK(dcp_character_integrity_settle(dir.c_str(), "CUSA10454", "SAVEDATA00") == 1);
    CharacterIntegrityStore settled(store);
    CHECK(settled.Load() && settled.ScopeFlags(kUsa, kSharedScope) == (kCheat | kIntegrityUnattributed) && ReadFile(store)[4] == 5);
    CHECK((Synced(user, {ids[0], ids[1], ids[2], ids[3], unsaved}) == std::vector<int>{0, 0, 0, 0, -1}));
    CHECK(!fs::exists(PendingIntegrityPath(user)));
    const std::vector<uint8_t> once = ReadFile(store);
    CHECK(dcp_character_integrity_settle(dir.c_str(), "CUSA10454", "SAVEDATA00") == 1 && ReadFile(store) == once);

    PlayInPlace(user, [](std::vector<uint8_t>& b) { PutCharacter(b, 2, 0, CharacterClass::kWizard, 0xD1, "LATE"); });
    CHECK((Synced(user, {PublishedAt(user, 2, 0)}) == std::vector<int>{0}));

    // Without the state from before the cheat (an earlier build, a lost file, a mark recorded after the save) every
    // character the save holds may be the one.
    for (const char* lost : {"earlier", "damaged", "late"}) {
        const fs::path other = root / (std::string("dcpn22gtm_awaiting_") + lost);
        fs::remove_all(other);
        WriteFile(SaveFile(other, kUsa), MakeFourCharacterSave());
        const std::vector<std::string> held = FourIds(other);
        const bool late = std::string(lost) == "late";
        CHECK(dcp_character_integrity_mark(other.string().c_str(), "CUSA10454", "SAVEDATA00", shared, 1,
                                           kCheat | kIntegrityUnresolved | (late ? kIntegrityAwaitingSave : 0)) == 1);
        CHECK(fs::exists(PendingIntegrityPath(other)) == !late);
        if (std::string(lost) == "earlier") fs::remove(PendingIntegrityPath(other));
        if (std::string(lost) == "damaged") WriteFile(PendingIntegrityPath(other), {'{', 'x'});
        CHECK(dcp_character_integrity_recover(other.string().c_str()) == 1);
        CHECK(Synced(other, held) == std::vector<int>(4, -1));
        CHECK(dcp_character_integrity_settle(other.string().c_str(), "CUSA10454", "SAVEDATA00") == 1);
        CHECK(Synced(other, held) == std::vector<int>(4, -1) && ReadFile(CharacterIntegrityStorePath(other))[4] == 5);
    }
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

// The game's identity block: the console address, a constant, a count and the DATA slot the character was created in.
void PutNative(std::vector<uint8_t>& bytes, int slot, int index, uint32_t count, int created_in) {
    const size_t at = RecordBase(slot, index) + kCharIdentity;
    const uint8_t console[8] = {0x02, 0xDC, 0x50, 0x00, 0x00, 0x01, 0x00, 0x00};
    std::memcpy(bytes.data() + at, console, sizeof(console));
    PutU32(bytes, at + 8, 0x5A17C3E0);
    PutU32(bytes, at + 12, count);
    bytes[at + 16] = 0;
    bytes[at + 17] = uint8_t(created_in);
}

// One save container played through the game's own operations, read back each time as after a restart.
struct SlotGame {
    fs::path user;
    SaveKey key;

    SlotGame(fs::path folder, SaveKey container) : user(std::move(folder)), key(std::move(container)) {
        fs::remove_all(user);
        std::vector<uint8_t> bytes = MakeFourCharacterSave();
        for (int i = 0; i < 4; ++i) PutNative(bytes, 0, i, 0x1D + uint32_t(i), 0);
        PutU32(bytes, 0, SaveCrc32(bytes));
        WriteFile(SaveFile(user, key), bytes);
    }
    void Play(const std::function<void(std::vector<uint8_t>&)>& play) {
        std::vector<uint8_t> bytes = ReadFile(SaveFile(user, key));
        play(bytes);
        PutU32(bytes, 0, SaveCrc32(bytes));
        std::fstream out(SaveFile(user, key), std::ios::binary | std::ios::in | std::ios::out);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    static void SaveAs(std::vector<uint8_t>& b, int from, int to) {
        std::memcpy(b.data() + RecordBase(to, 0), b.data() + RecordBase(from, 0), kCharacterCount * kCharacterStride + 0xD0);
    }
    static void Progress(std::vector<uint8_t>& b, int slot, int index) { ++b[RecordBase(slot, index) + 0x300]; }

    std::string Native(int slot, int index) const { return ScopeOf(SaveModel::FromFile(SaveFile(user, key)), slot, index); }
    void Cheat(int slot, int index) const {
        const std::string native = Native(slot, index);
        const char* names[] = {native.c_str()};
        CHECK(dcp_character_integrity_mark(user.string().c_str(), key.title_id.c_str(), key.save_dir.c_str(), names, 1, kCheat) == 1);
    }
    int Runtime(const std::string& native) const {
        return dcp_character_integrity(user.string().c_str(), key.title_id.c_str(), key.save_dir.c_str(), native.c_str());
    }
    character_sync::RuntimeIdentity Identify(const std::string& native) const {
        return character_sync::ResolveRuntimeIdentity(user, key.title_id, key.save_dir, native);
    }
    std::vector<std::string> Ids(int slot, bool canonical = true) const {
        const std::vector<DiscoveredSave> saves = DiscoverSaves(user, "");
        const character_sync::CharacterIds ids(user, saves);
        std::vector<std::string> out;
        for (const DiscoveredSave& save : saves)
            for (const CharacterView& character : save.model.slots()[size_t(slot)].characters)
                if (character.present) out.push_back(canonical ? ids.Canonical(save, character) : ids.Published(save, character));
        return out;
    }
    std::vector<int> Shown(int slot) const { return ShownAt(user, slot, key); }
    // The Online tab and the Leaderboards sync, one entry per character.
    std::map<std::string, int> Online() const {
        const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(user);
        CHECK(snapshot.complete);
        std::map<std::string, int> out;
        for (const character_sync::Character& c : snapshot.characters) CHECK(out.emplace(c.name, c.integrity).second);
        return out;
    }
};

const std::map<std::string, int> kOneCheater{{"HERO", int(kCheat)}, {"MAGE", 0}, {"ARCH", 0}, {"ANNA", 0}};
const std::vector<int> kOneCheaterShown{int(kCheat), 0, 0, 0};

std::string TextOf(const std::vector<std::string>& ids) {
    std::string text;
    for (const std::string& id : ids) text += ' ' + (id.empty() ? std::string("none") : id.substr(0, 9));
    return text.empty() ? " nothing" : text;
}

std::string TextOf(const std::vector<int>& integrity) {
    std::string text;
    for (const int value : integrity) {
        text += value == -1 ? " Unknown" : value == 0 ? " Clean" : value == int(kCheat) ? " CheatsUsed" : value == int(kEditor) ? " EditorUsed"
              : value == int(kCheat | kEditor) ? " CheatsAndEditor" : " " + std::to_string(value);
    }
    return text.empty() ? " nothing" : text;
}

// One DATA slot against what a scenario expects: the characters it is linked to, their integrity and why some are unknown.
std::string Describe(const SlotGame& game, int slot, const std::vector<std::string>& ids, const std::vector<int>& shown) {
    return "  scenario " + game.user.filename().string() + ", DATA slot " + std::to_string(slot + 1) + "\n    characters expected:" + TextOf(ids) +
           "; received:" + TextOf(game.Ids(slot)) + "\n    integrity expected:" + TextOf(shown) + "; received:" + TextOf(game.Shown(slot)) +
           "\n    " + IntegrityLine(game.user);
}

// CHARACTER-INTEGRITY-SLOT-DIVERGENCE-C8E4B2: one character cheated, the save is copied to other DATA slots and back, and
// every reader gives the same answer for the same character at every step.
void TestSaveAsKeepsEachCharacter(const fs::path& root) {
    for (const char* title : {"CUSA10454", "CUSA07001", "CUSA10209", "CUSA10487"}) {
        SlotGame game(root / (std::string("save_as_") + title), {title, "SAVEDATA00"});
        const std::vector<std::string> ids = game.Ids(0);
        CHECK(std::set<std::string>(ids.begin(), ids.end()).size() == 4);
        std::set<std::string> raw;
        const auto agree = [&](std::initializer_list<int> slots) {
            for (const int slot : slots) {
                CHECK(game.Ids(slot) == ids && game.Shown(slot) == kOneCheaterShown);
                for (const std::string& id : game.Ids(slot, false)) raw.insert(id);
                for (int i = 0; i < 4; ++i) {
                    const std::string native = game.Native(slot, i);
                    const character_sync::RuntimeIdentity identity = game.Identify(native);
                    CHECK(!identity.ambiguous && identity.id == ids[size_t(i)]);
                    CHECK(game.Runtime(native) == kOneCheaterShown[size_t(i)]);
                }
            }
            CHECK(game.Online() == kOneCheater);
        };
        CHECK(game.Online().at("HERO") == 0);
        game.Cheat(0, 0);
        agree({0});
        game.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
        agree({0, 1});

        // DATA slot 2 is loaded and played, then saved over slot 1.
        game.Play([](auto& b) { SlotGame::Progress(b, 1, 1); });
        agree({0, 1});
        game.Play([](auto& b) { SlotGame::SaveAs(b, 1, 0); });
        agree({0, 1});

        for (int round = 0; round < 6; ++round) {
            const int from = round % 3, to = (round + 1) % 3;
            game.Play([&](auto& b) {
                SlotGame::Progress(b, from, round % 4);
                SlotGame::SaveAs(b, from, to);
                if (round % 2) SlotGame::Progress(b, from, (round + 1) % 4);
            });
            if (round) agree({0, 1, 2});
        }
        // Slot 2 saved over slot 1, then played on, all between two reads.
        for (int round = 0; round < 5; ++round) {
            game.Play([](auto& b) {
                SlotGame::SaveAs(b, 1, 0);
                for (int i = 0; i < 4; ++i) SlotGame::Progress(b, 1, i);
            });
            agree({0, 1, 2});
        }
        // Slot 1 saved over slot 2, then played on.
        for (int round = 0; round < 3; ++round) {
            game.Play([](auto& b) {
                SlotGame::SaveAs(b, 0, 1);
                for (int i = 0; i < 4; ++i) SlotGame::Progress(b, 0, i);
            });
            agree({0, 1, 2});
        }
        CHECK(raw.size() <= 16);
        const std::vector<uint8_t> ledger = ReadFile(game.user / "character_lineage.json");
        const std::vector<uint8_t> marks = ReadFile(CharacterIntegrityStorePath(game.user));
        agree({0, 1, 2});
        CHECK(ReadFile(game.user / "character_lineage.json") == ledger && ReadFile(CharacterIntegrityStorePath(game.user)) == marks);

        // A cheat in one copy is the character's, whichever DATA slot is played afterwards.
        game.Cheat(2, 3);
        CHECK(game.Shown(0) == (std::vector<int>{int(kCheat), 0, 0, int(kCheat)}) && game.Shown(0) == game.Shown(2));
    }
}

// The first read of the save already finds the copy, played since it was made.
void TestCopyFoundLate(const fs::path& root) {
    SlotGame game(root / "copy_found_late", kUsa);
    game.Play([](auto& b) {
        SlotGame::SaveAs(b, 0, 1);
        for (int i = 0; i < 4; ++i) SlotGame::Progress(b, 1, i);
    });
    CHECK(game.Ids(0) == game.Ids(1) && game.Online().size() == 4);
    game.Cheat(1, 0);
    CHECK(game.Shown(0) == kOneCheaterShown && game.Shown(1) == kOneCheaterShown && game.Online() == kOneCheater);
}

// A clean character played from the copied DATA slot, beside an inactive cheater: its combat totals reach the local
// records and the batch, and a save-wide answer never stands for it.
void TestCopiedCharacterRanks(const fs::path& root) {
    SlotGame game(root / "copied_ranks", kUsa);
    game.Cheat(0, 0);
    game.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
    combat::Adventure interval;
    interval.publishing = true;
    std::vector<combat::Record> records, ranked;
    for (const int index : {0, 1}) {
        const character_sync::RuntimeIdentity identity = game.Identify(game.Native(1, index));
        combat::Record record{identity.id, index == 0 ? int(CharacterClass::kFighter) : int(CharacterClass::kWizard), {}};
        for (const combat::Metric metric : combat::kMetrics) combat::At(record.totals, metric) = 10 + index;
        records.push_back(record);
        if (combat::Eligible(interval, game.Runtime(identity.id))) ranked.push_back(record);
    }
    CHECK(combat::DistinctResolvedRecords(records).size() == 2);
    CHECK(ranked.size() == 1 && ranked.front().id == game.Ids(0)[1]);
    CHECK(combat::AddLocalRecords(game.user, records, std::string(32, 'a')) == combat::Saved::kSaved);
    const auto local = combat::ReadLocalRecords(game.user);
    CHECK(local.size() == 2 && std::ranges::count(local, ranked.front().id, &combat::Record::id) == 1);
    const net::Json batch = combat::BatchOf(ranked, std::string(32, 'a'));
    const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(game.user);
    const auto sent = std::ranges::find(snapshot.characters, batch["characters"].items()[0]["id"].as_string(),
                                        &character_sync::Character::id);
    CHECK(sent != snapshot.characters.end() && sent->integrity == 0);

    const int save = SessionIntegrityFlags(game.user, kUsa.title_id, kUsa.save_dir);
    CHECK(save == int(kCheat) && ResultIntegrity(std::nullopt, save) == -1 && ResultIntegrity(std::nullopt, 0) == 0);
    CHECK(ResultIntegrity(game.Runtime(game.Native(1, 1)), save) == 0 && ResultIntegrity(game.Runtime(game.Native(1, 0)), save) == 1);
}

// The ledger as a build before copies were linked left it: the second DATA slot's characters under ids of their own.
std::vector<std::string> UnlinkLedger(const fs::path& user) {
    const fs::path file = user / "character_lineage.json";
    const std::vector<uint8_t> bytes = ReadFile(file);
    const net::Json ledger = net::Json::parse(std::string(bytes.begin(), bytes.end())).value_or(net::Json());
    net::Json current = net::Json::Object();
    std::vector<std::string> copies;
    for (const auto& [origin, snapshot] : ledger["current"].members()) {
        net::Json rows = net::Json::Array();
        for (const net::Json& row : snapshot["rows"].items()) {
            net::Json stored = net::Json::Array();
            const bool copy = size_t(row.items()[3].as_int()) >= kDataSlotStride;
            if (copy) copies.push_back("l" + std::string(30, 'c') + (copies.size() < 10 ? "0" : "1") + std::to_string(copies.size() % 10));
            for (size_t i = 0; i < 5; ++i) stored.push(i == 2 && copy ? net::Json(copies.back()) : row.items()[i]);
            rows.push(std::move(stored));
        }
        net::Json kept = net::Json::Object();
        kept.set("digest", snapshot["digest"]);
        kept.set("file", snapshot["file"]);
        kept.set("rows", std::move(rows));
        current.set(origin, std::move(kept));
    }
    net::Json earlier = net::Json::Object();
    earlier.set("version", 1);
    earlier.set("current", std::move(current));
    earlier.set("archives", net::Json::Object());
    earlier.set("pending", net::Json::Object());
    const std::string text = earlier.dump();
    WriteFile(file, std::vector<uint8_t>(text.begin(), text.end()));
    return copies;
}

// Saves copied before this version: the copies join their originals; a mark whose character is proven by that is given
// back, and one that never said which character it reached is history.
void TestEarlierCopiesJoin(const fs::path& root) {
    constexpr uint32_t history = kIntegrityUnresolved | kIntegrityUnattributed;
    const auto earlier = [&](const char* name, const std::function<void(CharacterIntegrityStore&, const std::vector<std::string>&,
                                                                        const std::vector<std::string>&)>& mark) {
        SlotGame game(root / name, kUsa);
        const std::vector<std::string> originals = game.Ids(0);
        game.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
        CHECK(game.Ids(1) == originals);
        const std::vector<std::string> copies = UnlinkLedger(game.user);
        CHECK(copies.size() == 4);
        CharacterIntegrityStore store(CharacterIntegrityStorePath(game.user));
        mark(store, originals, copies);
        CHECK(store.Save());
        CHECK(game.Ids(0) == originals && game.Ids(1) == originals && game.Ids(1, false) == copies);
        return game;
    };

    // The reported state: 1 Cheats Used and 3 Unknown that became 1 and 7.
    const SlotGame reported = earlier("earlier_reported", [&](auto& store, const auto& originals, const auto&) {
        store.MarkScope(kUsa, originals[0], kCheat);
        for (size_t i = 1; i < 4; ++i) store.MarkScope(kUsa, originals[i], history);
        store.MarkScope(kUsa, kSharedScope, kCheat | kIntegrityUnattributed);
    });
    StampStoreVersion(reported.user, 3);
    CHECK(reported.Shown(0) == kOneCheaterShown && reported.Shown(1) == kOneCheaterShown && reported.Online() == kOneCheater);
    CHECK(IntegrityLine(reported.user).find("3 clean, 1 cheats, 0 Editor, 0 cheats and Editor, 0 unknown") != std::string::npos);

    // Marks on the copies alone count for the originals.
    const SlotGame copied = earlier("earlier_copy_marked", [&](auto& store, const auto&, const auto& copies) {
        store.MarkScope(kUsa, copies[0], kCheat);
    });
    CHECK(copied.Shown(0) == kOneCheaterShown && copied.Online() == kOneCheater);

    // A cheat kept on both twins because they could not be told apart belongs to the one character they are.
    const SlotGame proven = earlier("earlier_proven", [&](auto& store, const auto& originals, const auto& copies) {
        for (const auto& id : {originals[0], copies[0]}) store.MarkScope(kUsa, id, kIntegrityUnresolved);
        store.MarkScope(kUsa, kSharedScope, kCheat);
    });
    CHECK(proven.Shown(0) == kOneCheaterShown && proven.Shown(1) == kOneCheaterShown && proven.Online() == kOneCheater);

    // Unless a third marked character is gone: it may have been the one.
    const SlotGame orphan = earlier("earlier_orphan", [&](auto& store, const auto& originals, const auto& copies) {
        for (const auto& id : {originals[0], copies[0], "l" + std::string(32, 'e')}) store.MarkScope(kUsa, id, kIntegrityUnresolved);
        store.MarkScope(kUsa, kSharedScope, kCheat);
    });
    CHECK(orphan.Shown(0) == (std::vector<int>{-1, 0, 0, 0}) && orphan.Shown(1) == orphan.Shown(0));
}

// Characters that are not proven copies are never joined, and a slot's earlier occupants never classify later ones.
void TestUnrelatedCharactersStayApart(const fs::path& root) {
    SlotGame game(root / "unrelated", kUsa);
    const std::vector<std::string> ids = game.Ids(0);
    game.Cheat(0, 0);
    // Another game in DATA slot 2: the same count and classes, created there.
    game.Play([](auto& b) {
        SlotGame::SaveAs(b, 0, 1);
        for (int i = 0; i < 4; ++i) {
            PutNative(b, 1, i, 0x1D + uint32_t(i), 1);
            SlotGame::Progress(b, 1, i);
            b[RecordBase(1, i) + kCharName] = 'X';
        }
    });
    const std::vector<std::string> others = game.Ids(1);
    CHECK(others.size() == 4 && std::ranges::none_of(others, [&](const auto& id) { return std::ranges::find(ids, id) != ids.end(); }));
    CHECK(game.Shown(0) == kOneCheaterShown && game.Shown(1) == std::vector<int>(4, 0) && game.Online().size() == 8);

    // Slot 1 is saved over them: they are gone, and slot 2 now holds slot 1's characters.
    game.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
    CHECK(game.Ids(1) == ids && game.Shown(1) == kOneCheaterShown && game.Online() == kOneCheater);

    // The cheater is deleted from both and its place given to a new character.
    game.Play([](auto& b) {
        for (int slot : {0, 1}) {
            PutCharacter(b, slot, 0, CharacterClass::kFighter, 0x21, "NEWB");
            PutNative(b, slot, 0, 0x30, 0);
        }
    });
    CHECK(game.Shown(0) == std::vector<int>(4, 0) && game.Shown(1) == std::vector<int>(4, 0));
    CHECK(game.Online().size() == 4 && game.Online().at("NEWB") == 0);

    // A New Game's first character repeats the identity of one that lives on in slot 2. It is another character, and its
    // mark does not stay in the slot when slot 2 is saved over it.
    SlotGame again(root / "new_game", kUsa);
    again.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
    const std::vector<std::string> first = again.Ids(1);
    again.Play([](auto& b) {
        for (int i = 0; i < 4; ++i) {
            PutU32(b, RecordBase(0, i), kEmptyRecordFill);
            b[RecordBase(0, i) + kCharName] = 0;
        }
    });
    CHECK(again.Ids(0).empty() && again.Ids(1) == first);
    again.Play([](auto& b) {
        PutCharacter(b, 0, 0, CharacterClass::kFighter, 0x21, "NEWG");
        PutNative(b, 0, 0, 0x1D, 0);
        b[RecordBase(0, 0) + 0x300] = 9;
    });
    const std::vector<std::string> created = again.Ids(0);
    CHECK(created.size() == 1 && created[0] != first[0] && again.Native(0, 0) == again.Native(1, 0));
    CHECK(MarkIntegrityScopes(again.user, kUsa, created, kCheat) == MarkResult::kMarked);
    CHECK(again.Shown(0) == std::vector<int>{int(kCheat)} && again.Shown(1) == (std::vector<int>{-1, 0, 0, 0}));
    again.Play([](auto& b) { SlotGame::SaveAs(b, 1, 0); });
    CHECK(again.Ids(0) == first && again.Shown(0) == std::vector<int>(4, 0) && again.Shown(1) == std::vector<int>(4, 0));

    // Two records with one game identity and nothing that proves a copy stay two characters, unknown after a cheat.
    const fs::path user = root / "unproven_twins";
    fs::remove_all(user);
    std::vector<uint8_t> bytes = MakeSave();
    PutCharacter(bytes, 1, 0, CharacterClass::kFighter, 0x21, "TWIN");
    bytes[RecordBase(1, 0) + 0x300] = 7;
    PutU32(bytes, 0, SaveCrc32(bytes));
    WriteFile(SaveFile(user, kUsa), bytes);
    const std::string native = ScopeOf(SaveModel::FromBytes(bytes), 0, 0);
    const character_sync::RuntimeIdentity identity =
        character_sync::ResolveRuntimeIdentity(user, kUsa.title_id, kUsa.save_dir, native);
    CHECK(identity.ambiguous && identity.id.empty());
    const char* names[] = {native.c_str()};
    CHECK(dcp_character_integrity_mark(user.string().c_str(), "CUSA10454", "SAVEDATA00", names, 1, kCheat) == 1);
    CHECK(ShownAt(user, 0) == std::vector<int>{-1} && ShownAt(user, 1) == std::vector<int>{-1});
    CHECK(IntegrityLine(user).find("2 cheat on a character with the same game identity") != std::string::npos);
}

// A New Game's 28 AI companions, as the game draws them: the class and name of each are the playthrough's own.
void PutCompanions(std::vector<uint8_t>& b, int slot, int seed, uint32_t first = 1, int count = 28) {
    for (int i = 0; i < 58; ++i) std::memset(b.data() + RecordBase(slot, 16 + i) + 0xD0, 0, kCharacterStride);
    for (int i = 0; i < count; ++i) {
        const size_t at = RecordBase(slot, 16 + i);
        const uint32_t number = first + uint32_t(i);
        PutNative(b, slot, 16 + i, number, 0);
        b[at + kCharClass] = uint8_t((number + uint32_t(seed)) % 6);
        b[at + kCharName] = uint8_t('A' + seed);
        PutU16(b, at + kCharName + 1, uint16_t(number));
    }
}

void PutClock(std::vector<uint8_t>& b, int slot, uint32_t created, uint32_t seconds) {
    PutU32(b, size_t(slot) * kDataSlotStride + kDataSlotCreatedOffset, created);
    PutU32(b, size_t(slot) * kDataSlotStride + kDataSlotPlayTimeOffset, seconds);
}

// Save As: the whole DATA slot.
void CopySlot(std::vector<uint8_t>& b, int from, int to) {
    const auto at = [&](int slot) { return b.data() + size_t(slot) * kDataSlotStride + kCharacterOffset; };
    std::memcpy(at(to), at(from), kDataSlotStride - kCharacterOffset);
}

// The game clears the DATA slot, draws companions and numbers from 1 again: the first character gets number 29.
void NewGame(std::vector<uint8_t>& b, int slot, int seed, const char* name) {
    for (int i = 0; i < int(kCharacterCount); ++i) {
        std::memset(b.data() + RecordBase(slot, i) + 0xD0, 0, kCharacterStride);
        PutU32(b, RecordBase(slot, i), kEmptyRecordFill);
    }
    PutCompanions(b, slot, seed);
    PutCharacter(b, slot, 0, CharacterClass::kFighter, 0x21, name);
    PutNative(b, slot, 0, 0x1D, 0);
    PutClock(b, slot, 0x1D, 600);
}

// The Fighter used cheats, the Wizard was edited, and nobody played it but this playthrough.
SlotGame PlaythroughGame(const fs::path& folder, const SaveKey& key) {
    SlotGame game(folder, key);
    game.Play([](auto& b) {
        PutCompanions(b, 0, 1);
        PutClock(b, 0, 0x20, 5000);
    });
    const std::vector<std::string> ids = game.Ids(0);
    game.Cheat(0, 0);
    CHECK(MarkIntegrityScopes(game.user, key, std::vector<std::string>{ids[1]}, kEditor) == MarkResult::kMarked);
    CHECK(dcp_character_integrity_recover(game.user.string().c_str()) == 1 && !fs::exists(PendingIntegrityPath(game.user)));
    return game;
}

// CHARACTER-INTEGRITY-FINAL-FIX-D9A7E3: a New Game's first character repeats the identity, and here the whole record, of
// the one it replaces. It is another character and inherits nothing; a copy of the old one keeps every mark.
void TestNewGameInheritsNothing(const fs::path& root) {
    const std::vector<int> played{int(kCheat), int(kEditor), 0, 0};
    for (const char* title : {"CUSA10454", "CUSA07001", "CUSA10209", "CUSA10487"}) {
        const SaveKey key{title, "SAVEDATA00"};
        SlotGame game = PlaythroughGame(root / (std::string("new_game_") + title), key);
        const std::vector<std::string> ids = game.Ids(0);
        const std::string native = game.Native(0, 0);
        CHECK(game.Shown(0) == played);
        game.Play([](auto& b) { CopySlot(b, 0, 1); });
        CHECK(game.Ids(1) == ids && game.Shown(1) == played);

        // Both DATA slots change between two reads: slot 1 is a New Game, slot 2 was played on.
        game.Play([](auto& b) {
            NewGame(b, 0, 7, "NEWG");
            SlotGame::Progress(b, 1, 0);
            PutClock(b, 1, 0x20, 5600);
        });
        const std::vector<std::string> created = game.Ids(0);
        CHECK(game.Native(0, 0) == native && created.size() == 1 && std::ranges::find(ids, created[0]) == ids.end());
        CHECK(game.Shown(0) == std::vector<int>{0} && game.Ids(1) == ids && game.Shown(1) == played);
        const auto online = game.Online();
        CHECK(online.size() == 5 && online.at("NEWG") == 0 && online.at("HERO") == int(kCheat) && online.at("MAGE") == int(kEditor));

        // It is a character of its own from then on, through saves, copies and restarts.
        game.Play([](auto& b) {
            SlotGame::Progress(b, 0, 0);
            CopySlot(b, 0, 2);
        });
        CHECK(game.Ids(0) == created && game.Ids(2) == created && game.Shown(0) == std::vector<int>{0} && game.Shown(2) == std::vector<int>{0});
        const std::vector<uint8_t> ledger = ReadFile(game.user / "character_lineage.json");
        CHECK(game.Ids(0) == created && ReadFile(game.user / "character_lineage.json") == ledger);

        // The old game saved over the new one brings its marks back with it.
        game.Play([](auto& b) { CopySlot(b, 1, 0); });
        CHECK(game.Ids(0) == ids && game.Shown(0) == played && game.Shown(2) == std::vector<int>{0});
    }

    // No copy is left, and the New Game follows the old save directly.
    SlotGame alone = PlaythroughGame(root / "new_game_alone", kUsa);
    const std::vector<std::string> before = alone.Ids(0);
    alone.Play([](auto& b) { NewGame(b, 0, 9, "HERO"); });
    CHECK(alone.Ids(0).size() == 1 && alone.Ids(0)[0] != before[0] && alone.Shown(0) == std::vector<int>{0});

    // A character deleted and created again within the playthrough has the next number.
    SlotGame recreated = PlaythroughGame(root / "new_game_recreated", kUsa);
    recreated.Play([](auto& b) {
        PutCharacter(b, 0, 0, CharacterClass::kFighter, 0x21, "HERO");
        PutNative(b, 0, 0, 0x21, 0);
        PutClock(b, 0, 0x21, 5100);
    });
    CHECK(recreated.Shown(0) == (std::vector<int>{0, int(kEditor), 0, 0}));

    // Playing on replaces the companions little by little: the characters stay the same.
    SlotGame longer = PlaythroughGame(root / "new_game_after_long_play", kUsa);
    const std::vector<std::string> kept = longer.Ids(0);
    for (int step = 1; step <= 12; ++step) {
        longer.Play([&](auto& b) {
            PutCompanions(b, 0, 1, 1 + uint32_t(step) * 20);
            PutClock(b, 0, 0x20 + uint32_t(step) * 20, 5000 + uint32_t(step) * 900);
            SlotGame::Progress(b, 0, 0);
        });
        CHECK(longer.Ids(0) == kept && longer.Shown(0) == played);
    }
    longer.Play([](auto& b) { NewGame(b, 0, 11, "HERO"); });
    CHECK(longer.Ids(0)[0] != kept[0] && longer.Shown(0) == std::vector<int>{0});

    // First seen when none of the first companions were left: the creation number started over.
    SlotGame late(root / "new_game_seen_late", kUsa);
    late.Play([](auto& b) {
        PutCompanions(b, 0, 1, 900);
        PutClock(b, 0, 950, 90000);
    });
    const std::vector<std::string> veteran = late.Ids(0);
    late.Cheat(0, 0);
    late.Play([](auto& b) { NewGame(b, 0, 3, "HERO"); });
    CHECK(late.Ids(0).size() == 1 && late.Ids(0)[0] != veteran[0] && late.Shown(0) == std::vector<int>{0});

    // A mark an earlier build kept under the game identity belongs to the character it named, not to the next one.
    SlotGame earlier(root / "new_game_identity_mark", kUsa);
    earlier.Play([](auto& b) {
        PutCompanions(b, 0, 1);
        PutClock(b, 0, 0x20, 5000);
    });
    const std::string identity = earlier.Native(0, 0);
    CHECK(MarkIntegrityScopes(earlier.user, kUsa, std::vector<std::string>{identity}, kCheat) == MarkResult::kMarked);
    CHECK(earlier.Shown(0) == kOneCheaterShown);
    earlier.Play([](auto& b) {
        CopySlot(b, 0, 1);
        NewGame(b, 0, 5, "NEWG");
    });
    CHECK(earlier.Shown(0) == std::vector<int>{0} && earlier.Shown(1) == kOneCheaterShown);
}

// A save taken earlier in the same playthrough holds the same characters, however it returns to the container.
void TestImportsKeepOrSeparateCharacters(const fs::path& root) {
    SlotGame game(root / "imports", kUsa);
    game.Play([](auto& b) {
        PutCompanions(b, 0, 1);
        PutClock(b, 0, 0x20, 5000);
    });
    const std::vector<std::string> ids = game.Ids(0);
    std::vector<uint8_t> older = ReadFile(SaveFile(game.user, kUsa));
    SlotGame::Progress(older, 0, 3);
    PutClock(older, 0, 0x20, 4000);
    PutU32(older, 0, SaveCrc32(older));
    std::vector<uint8_t> foreign = older;
    NewGame(foreign, 0, 13, "ELSE");
    PutU32(foreign, 0, SaveCrc32(foreign));

    game.Cheat(0, 0);
    game.Play([](auto& b) { for (int i = 0; i < 4; ++i) SlotGame::Progress(b, 0, i); });
    const auto replace_with = [&](const std::vector<uint8_t>& bytes) {
        const SaveEdit open = OpenEdit(game.user);
        CHECK(character_sync::PrepareReplacement(game.user, open.save(), bytes));
        WriteFile(SaveFile(game.user, kUsa), bytes);
    };
    replace_with(older);
    CHECK(game.Ids(0) == ids && game.Shown(0) == kOneCheaterShown);
    const std::vector<uint8_t> marked = ReadFile(SaveFile(game.user, kUsa));
    replace_with(foreign);
    CHECK(game.Ids(0).size() == 1 && game.Ids(0)[0] != ids[0] && game.Shown(0) == std::vector<int>{0});
    replace_with(marked);
    CHECK(game.Ids(0) == ids && game.Shown(0) == kOneCheaterShown);

    // The file put back by hand, outside the launcher.
    std::vector<uint8_t> manual = marked;
    SlotGame::Progress(manual, 0, 1);
    PutU32(manual, 0, SaveCrc32(manual));
    fs::rename(SaveFile(game.user, kUsa), game.user / "moved.dat");
    WriteFile(SaveFile(game.user, kUsa), manual);
    CHECK(game.Ids(0) == ids && game.Shown(0) == kOneCheaterShown);
}

// A cheat used before its character can be told: only the characters played since it can be the one.
void TestUnattributedCheatReachesOnlyPlayers(const fs::path& root) {
    const char* shared[] = {"shared"};
    const auto unattributed = [&](const SlotGame& game) {
        CHECK(dcp_character_integrity_mark(game.user.string().c_str(), "CUSA10454", "SAVEDATA00", shared, 1,
                                           kCheat | kIntegrityUnresolved) == 1);
    };
    const auto settle = [](const SlotGame& game) {
        return dcp_character_integrity_settle(game.user.string().c_str(), "CUSA10454", "SAVEDATA00");
    };
    const auto restart = [](const SlotGame& game) { return dcp_character_integrity_recover(game.user.string().c_str()); };
    const auto started = [&](const char* name) {
        SlotGame game(root / name, kUsa);
        game.Play([](auto& b) {
            PutClock(b, 0, 0x20, 5000);
            PutCharacter(b, 1, 0, CharacterClass::kSorceress, 0xB1, "SORC");
            PutClock(b, 1, 0x20, 7000);
        });
        CHECK(game.Shown(0) == std::vector<int>(4, 0) && game.Shown(1) == std::vector<int>{0});
        return game;
    };
    const std::vector<int> clean(4, 0), all(4, -1), elf{0, 0, -1, 0};

    // Nothing is settled by a save that changed no character, nor by the byte the game rewrites in an idle DATA slot.
    SlotGame game = started("players_settle");
    unattributed(game);
    CHECK(game.Shown(0) == all && game.Shown(1) == std::vector<int>{-1});
    CHECK(settle(game) == 1 && game.Shown(0) == all);
    game.Play([](auto& b) { b[RecordBase(1, 0) + 0x317] ^= 1; });
    CHECK(settle(game) == 1 && game.Shown(0) == all);
    game.Play([](auto& b) {
        SlotGame::Progress(b, 0, 2);
        PutClock(b, 0, 0x20, 5100);
    });
    CHECK(settle(game) == 1 && game.Shown(0) == elf && game.Shown(1) == std::vector<int>{0});
    CHECK(SessionIntegrityFlags(game.user, "CUSA10454", "SAVEDATA00") == int(kCheat));

    // Two characters played between the cheat and the save: either can be the one.
    SlotGame two = started("players_switch");
    unattributed(two);
    two.Play([](auto& b) {
        SlotGame::Progress(b, 0, 0);
        SlotGame::Progress(b, 0, 2);
        PutClock(b, 0, 0x20, 5100);
    });
    CHECK(settle(two) == 1 && two.Shown(0) == (std::vector<int>{-1, 0, -1, 0}));

    // The game closed without saving: no saved character gained, and the container keeps the cheat.
    SlotGame closed = started("players_closed");
    unattributed(closed);
    CHECK(restart(closed) == 1 && closed.Shown(0) == clean && closed.Shown(1) == std::vector<int>{0});
    CHECK(!fs::exists(PendingIntegrityPath(closed.user)));
    CHECK(SessionIntegrityFlags(closed.user, "CUSA10454", "SAVEDATA00") == int(kCheat));

    // It closed after the save was written but before the mark was settled.
    SlotGame crashed = started("players_crashed");
    unattributed(crashed);
    crashed.Play([](auto& b) {
        SlotGame::Progress(b, 0, 2);
        PutClock(b, 0, 0x20, 5100);
    });
    CHECK(restart(crashed) == 1 && crashed.Shown(0) == elf && crashed.Shown(1) == std::vector<int>{0});

    // At the cap the play time no longer moves, so every changed record counts.
    SlotGame capped = started("players_capped");
    capped.Play([](auto& b) { PutClock(b, 0, 0x20, kMaxPlayTime); });
    unattributed(capped);
    capped.Play([](auto& b) { SlotGame::Progress(b, 0, 2); });
    CHECK(settle(capped) == 1 && capped.Shown(0) == elf);
}

// The runtime knows a character by its game identity, which a New Game and a saved character can share.
void TestSharedIdentityCheatFollowsThePlayer(const fs::path& root) {
    const auto settle = [](const SlotGame& game) {
        CHECK(dcp_character_integrity_settle(game.user.string().c_str(), "CUSA10454", "SAVEDATA00") == 1);
    };
    const auto started = [&](const char* name) {
        SlotGame game(root / name, kUsa);
        game.Play([](auto& b) {
            PutCompanions(b, 0, 1);
            PutClock(b, 0, 0x20, 5000);
            CopySlot(b, 0, 1);
        });
        CHECK(game.Shown(0) == std::vector<int>(4, 0) && game.Ids(1) == game.Ids(0));
        return game;
    };

    // The New Game cheats before its first save, while the file still holds the old character.
    SlotGame unsaved = started("identity_unsaved");
    unsaved.Cheat(0, 0);
    unsaved.Play([](auto& b) { NewGame(b, 0, 7, "NEWG"); });
    settle(unsaved);
    CHECK(unsaved.Shown(0) == std::vector<int>{int(kCheat)} && unsaved.Shown(1) == std::vector<int>(4, 0));

    // Both are saved: unknown until the save shows which of them was played.
    SlotGame both = started("identity_both");
    both.Play([](auto& b) { NewGame(b, 0, 7, "NEWG"); });
    CHECK(both.Shown(0) == std::vector<int>{0} && both.Shown(1) == std::vector<int>(4, 0));
    both.Cheat(0, 0);
    CHECK(both.Shown(0) == std::vector<int>{-1} && both.Shown(1) == (std::vector<int>{-1, 0, 0, 0}));
    both.Play([](auto& b) {
        SlotGame::Progress(b, 0, 0);
        PutClock(b, 0, 0x1D, 900);
    });
    settle(both);
    CHECK(both.Shown(0) == std::vector<int>{int(kCheat)} && both.Shown(1) == std::vector<int>(4, 0));

    // The character the file holds is the one that played: its mark stays.
    SlotGame known = started("identity_known");
    known.Cheat(0, 0);
    known.Play([](auto& b) {
        SlotGame::Progress(b, 0, 0);
        PutClock(b, 0, 0x20, 5100);
    });
    settle(known);
    CHECK(known.Shown(0) == kOneCheaterShown && known.Shown(1) == kOneCheaterShown && !fs::exists(PendingIntegrityPath(known.user)));

    // A cheat of a character that was never saved stays with the container, not with the next one of that identity.
    SlotGame lost(root / "identity_never_saved", kUsa);
    CHECK(lost.Shown(0) == std::vector<int>(4, 0));
    std::vector<uint8_t> later = ReadFile(SaveFile(lost.user, kUsa));
    const auto create = [](std::vector<uint8_t>& b) { PutCharacter(b, 1, 0, CharacterClass::kSorceress, 0xB1, "NEWB"); };
    create(later);
    PutU32(later, 0, SaveCrc32(later));
    const std::string native = ScopeOf(SaveModel::FromBytes(later), 1, 0);
    const char* names[] = {native.c_str()};
    CHECK(dcp_character_integrity_mark(lost.user.string().c_str(), "CUSA10454", "SAVEDATA00", names, 1, kCheat) == 1);
    CHECK(dcp_character_integrity_recover(lost.user.string().c_str()) == 1);
    lost.Play(create);
    CHECK(lost.Shown(1) == std::vector<int>{0} && lost.Shown(0) == std::vector<int>(4, 0));
    CHECK(SessionIntegrityFlags(lost.user, "CUSA10454", "SAVEDATA00") == int(kCheat));
}

// The running game: its working copy of one DATA slot, observed each frame, beside the container that holds the saves.
struct LiveGame {
    SlotGame& game;
    int slot = 0;
    std::vector<uint8_t> memory = {};

    explicit LiveGame(SlotGame& played) : game(played) { character_sync::LeaveLiveCampaign(); }
    ~LiveGame() { character_sync::LeaveLiveCampaign(); }
    LiveGame(const LiveGame&) = delete;
    LiveGame& operator=(const LiveGame&) = delete;

    std::string User() const { return game.user.string(); }
    bool Frame() {
        const std::span<const uint8_t> all(memory);
        const bool began = character_sync::ObserveLiveCampaign(
            all.subspan(size_t(slot) * kDataSlotStride + 0x50, character_sync::kLivePlayDataSize), slot);
        if (began) CHECK(dcp_character_integrity_recover(User().c_str()) == 1);
        return began;
    }
    void Title() const { character_sync::LeaveLiveCampaign(); }
    bool Load(int data_slot) {
        Title();
        slot = data_slot;
        memory = ReadFile(SaveFile(game.user, game.key));
        return Frame();
    }
    bool Begin(int data_slot, int seed, const char* name) {
        Title();
        slot = data_slot;
        memory = ReadFile(SaveFile(game.user, game.key));
        NewGame(memory, slot, seed, name);
        PutClock(memory, slot, 0x1D, 5);
        return Frame();
    }
    uint32_t At(size_t offset) const {
        uint32_t value = 0;
        std::memcpy(&value, memory.data() + size_t(slot) * kDataSlotStride + offset, sizeof(value));
        return value;
    }
    // One minute, in which these characters gained something.
    void Play(std::initializer_list<int> characters) {
        for (const int index : characters) SlotGame::Progress(memory, slot, index);
        PutClock(memory, slot, At(kDataSlotCreatedOffset), At(kDataSlotPlayTimeOffset) + 60);
        CHECK(!Frame());
    }
    void Create(int index, CharacterClass klass, const char* name, int created_in) {
        const uint32_t count = At(kDataSlotCreatedOffset) + 1;
        PutCharacter(memory, slot, index, klass, 0x21, name);
        PutNative(memory, slot, index, count, created_in);
        PutClock(memory, slot, count, At(kDataSlotPlayTimeOffset) + 1);
        CHECK(!Frame());
    }
    std::string Native(int index) const {
        std::vector<uint8_t> bytes = memory;
        PutU32(bytes, 0, SaveCrc32(bytes));
        return ScopeOf(SaveModel::FromBytes(bytes), slot, index);
    }
    int Mark(const std::string& scope, uint32_t bits) const {
        const char* scopes[] = {scope.c_str()};
        return dcp_character_integrity_mark_in(User().c_str(), game.key.title_id.c_str(), game.key.save_dir.c_str(),
                                               character_sync::LiveGeneration().c_str(), scopes, 1, bits);
    }
    void Cheat(int index) const { CHECK(Mark(Native(index), kCheat) == 1); }
    void Write(int data_slot) {
        character_sync::MoveLiveCampaign(data_slot);
        const auto copy = [&](std::vector<uint8_t>& b) {
            const auto at = [](int s) { return size_t(s) * kDataSlotStride + kCharacterOffset; };
            std::copy_n(memory.begin() + std::ptrdiff_t(at(slot)), kDataSlotStride - kCharacterOffset, b.begin() + std::ptrdiff_t(at(data_slot)));
        };
        game.Play(copy);
        if (data_slot != slot) copy(memory);
        slot = data_slot;
    }
    void Settle() const { CHECK(dcp_character_integrity_settle(User().c_str(), game.key.title_id.c_str(), game.key.save_dir.c_str()) == 1); }
    void Save(int data_slot) {
        Write(data_slot);
        Settle();
    }
    // The process ended and another one started.
    void Restart() const {
        Title();
        CHECK(dcp_character_integrity_recover(User().c_str()) == 1);
    }
    bool Waits() const { return fs::exists(PendingIntegrityPath(game.user)); }

    void KeepTotals(int index, int64_t damage, const char* adventure, bool eligible = true) const {
        combat::WaitingTotals totals;
        totals.adventure = adventure;
        totals.title_id = game.key.title_id;
        totals.save_dir = game.key.save_dir;
        totals.native = Native(index);
        totals.klass = memory[RecordBase(slot, index) + kCharClass];
        combat::At(totals.totals, combat::Metric::kTotalDamage) = damage;
        totals.eligible = eligible;
        totals.campaign = character_sync::LiveCampaign().value();
        CHECK(combat::KeepWaitingTotals(game.user, totals));
    }
    std::map<std::string, int64_t> LocalDamage() const {
        std::map<std::string, int64_t> out;
        for (const combat::Record& record : combat::ReadLocalRecords(game.user))
            out[record.id] = combat::At(record.totals, combat::Metric::kTotalDamage).value_or(0);
        return out;
    }
};

constexpr char kAdventureA[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
constexpr char kAdventureB[] = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
const std::vector<int> kFourClean(4, 0);

// Four characters of a playthrough the ledger knows; `cheated` is the one that used cheats, or -1.
SlotGame SavedGame(const fs::path& folder, int cheated = -1, const SaveKey& key = kUsa) {
    SlotGame game(folder, key);
    game.Play([](auto& b) {
        PutCompanions(b, 0, 1);
        PutClock(b, 0, 0x20, 5000);
    });
    CHECK(game.Shown(0) == kFourClean);
    if (cheated >= 0) game.Cheat(0, cheated);
    CHECK(dcp_character_integrity_recover(game.user.string().c_str()) == 1);
    return game;
}

// CHARACTER-INTEGRITY-LAST-GAPS-B4F8C2: until its first save a New Game is nobody the container holds, whatever identity
// its character repeats.
void TestNewGameBeforeItsFirstSave(const fs::path& root) {
    for (const char* title : {"CUSA10454", "CUSA07001", "CUSA10209", "CUSA10487"}) {
        for (const bool old_cheated : {false, true}) {
            for (const bool cheats : {false, true}) {
                SlotGame game = SavedGame(root / (std::string("first_save_") + title + (old_cheated ? "_c" : "_o") + (cheats ? "c" : "o")),
                                          old_cheated ? 0 : -1, {title, "SAVEDATA00"});
                const std::vector<int> old = old_cheated ? kOneCheaterShown : kFourClean;
                game.Play([](auto& b) { CopySlot(b, 0, 1); });
                const std::vector<std::string> ids = game.Ids(0);
                const auto before = game.Online();
                const uint32_t flags = StoredFlags(game.user, game.key);

                LiveGame live(game);
                CHECK(live.Begin(0, 7, "NEWG") && !live.Frame());
                const std::string native = live.Native(0);
                CHECK(native == game.Native(0, 0));
                if (cheats) live.Cheat(0);
                live.Play({0});
                CHECK(game.Ids(0) == ids && game.Shown(0) == old && game.Shown(1) == old && game.Online() == before);
                CHECK(StoredFlags(game.user, game.key) == flags);
                const character_sync::RuntimeIdentity unsaved = game.Identify(native);
                CHECK(unsaved.id.empty() && !unsaved.ambiguous);
                CHECK(game.Runtime(native) == (cheats ? int(kCheat) : -1));

                live.Save(0);
                const std::vector<std::string> created = game.Ids(0);
                const int expected = cheats ? int(kCheat) : 0;
                CHECK(created.size() == 1 && std::ranges::find(ids, created[0]) == ids.end());
                CHECK(game.Shown(0) == std::vector<int>{expected} && game.Shown(1) == old && !live.Waits());
                CHECK(game.Identify(native).id == created[0] && game.Runtime(native) == expected);

                // Save As, play on and restart: the same character with the same marks.
                live.Play({0});
                live.Save(2);
                CHECK(game.Ids(2) == created && game.Ids(0) == created && game.Shown(2) == std::vector<int>{expected});
                live.Restart();
                CHECK(live.Load(1) && game.Shown(1) == old && game.Shown(0) == std::vector<int>{expected});
                CHECK(game.Identify(native).id == ids[0] && game.Runtime(native) == old[0]);
            }
        }
    }
}

// Save As is the first save, the party changes before it, and a cheat whose character is unknown stays in its campaign.
void TestFirstSaveReachesItsOwnCharacters(const fs::path& root) {
    SlotGame elsewhere = SavedGame(root / "first_save_as");
    LiveGame saved_as(elsewhere);
    saved_as.Begin(0, 7, "NEWG");
    saved_as.Cheat(0);
    saved_as.Save(1);
    CHECK(elsewhere.Shown(0) == kFourClean && elsewhere.Shown(1) == std::vector<int>{int(kCheat)});

    SlotGame switched = SavedGame(root / "first_save_switch");
    const std::vector<std::string> old = switched.Ids(0);
    LiveGame two(switched);
    two.Begin(0, 7, "NEWG");
    two.KeepTotals(0, 40, kAdventureA);
    two.Create(1, CharacterClass::kWizard, "SWIT", 0);
    two.Play({1});
    two.Cheat(1);
    two.KeepTotals(1, 70, kAdventureB);
    CHECK(switched.Shown(0) == kFourClean && combat::ResolveWaitingTotals(switched.user, false).empty());
    two.Save(0);
    CHECK(switched.Shown(0) == (std::vector<int>{0, int(kCheat)}));
    const std::vector<std::string> ids = switched.Ids(0);
    const auto resolved = combat::ResolveWaitingTotals(switched.user, false);
    CHECK(resolved.size() == 2 && resolved[0].record.id == ids[0] && resolved[0].eligible && resolved[1].record.id == ids[1] &&
          !resolved[1].eligible);
    CHECK((two.LocalDamage() == std::map<std::string, int64_t>{{ids[0], 40}, {ids[1], 70}}) && std::ranges::find(old, ids[0]) == old.end());

    SlotGame unknown = SavedGame(root / "first_save_unknown");
    unknown.Play([](auto& b) { CopySlot(b, 0, 1); });
    LiveGame somebody(unknown);
    somebody.Begin(0, 7, "NEWG");
    CHECK(somebody.Mark("shared", kCheat | kIntegrityUnresolved) == 1 && unknown.Shown(0) == kFourClean);
    somebody.Save(0);
    CHECK(unknown.Shown(0) == std::vector<int>{-1} && unknown.Shown(1) == kFourClean);
    CHECK(StoredFlags(unknown.user) == kCheat);

    SlotGame gold = SavedGame(root / "first_save_gold");
    LiveGame rich(gold);
    rich.Begin(0, 7, "NEWG");
    CHECK(rich.Mark("shared", kCheat) == 1 && StoredFlags(gold.user) == 0);
    rich.Save(0);
    CHECK(StoredFlags(gold.user) == kCheat && gold.Shown(0) == std::vector<int>{0});
}

// What a campaign never saved reaches nobody: not the save it was started over, not the next campaign.
void TestUnsavedCampaignLeavesNothing(const fs::path& root) {
    SlotGame closed = SavedGame(root / "closed_without_saving");
    {
        LiveGame live(closed);
        live.Begin(0, 7, "NEWG");
        live.Cheat(0);
        live.KeepTotals(0, 90, kAdventureA);
        CHECK(live.Waits() && combat::ReadWaitingTotals(closed.user).size() == 1);
        live.Restart();
        CHECK(!live.Waits() && closed.Shown(0) == kFourClean && StoredFlags(closed.user) == 0);
        CHECK(combat::ResolveWaitingTotals(closed.user, true).empty() && combat::ReadWaitingTotals(closed.user).empty());
        CHECK(live.LocalDamage().empty());
        live.Load(0);
        live.Play({0, 1, 2, 3});
        live.Save(0);
        CHECK(closed.Shown(0) == kFourClean);
    }

    for (const bool another_new_game : {true, false}) {
        SlotGame game = SavedGame(root / (another_new_game ? "changed_to_new" : "changed_to_saved"));
        LiveGame live(game);
        live.Begin(0, 7, "NEWG");
        const std::string first = character_sync::LiveGeneration();
        live.Cheat(0);
        live.KeepTotals(0, 90, kAdventureA);
        CHECK(another_new_game ? live.Begin(0, 9, "NEXT") : live.Load(0));
        CHECK(character_sync::LiveGeneration() != first && !live.Waits());
        CHECK(combat::ResolveWaitingTotals(game.user, false).empty() && combat::ReadWaitingTotals(game.user).empty());
        live.KeepTotals(0, 10, kAdventureB);
        live.Play({0});
        live.Save(0);
        CHECK(game.Shown(0) == (another_new_game ? std::vector<int>{0} : kFourClean));
        CHECK(combat::ResolveWaitingTotals(game.user, false).size() == 1);
        CHECK((live.LocalDamage() == std::map<std::string, int64_t>{{game.Ids(0)[0], 10}}));
    }
}

// Totals reach the lobby once, under the new character's id, however the delivery is interrupted.
void TestWaitingTotalsCountOnce(const fs::path& root) {
    SlotGame game = SavedGame(root / "waiting_totals", 0);
    const std::vector<std::string> old = game.Ids(0);
    LiveGame live(game);
    live.Begin(0, 7, "NEWG");
    live.Play({0});
    live.KeepTotals(0, 100, kAdventureA);
    CHECK(combat::ResolveWaitingTotals(game.user, false).empty() && live.LocalDamage().empty());
    live.Play({0});
    live.Save(0);
    const std::string id = game.Ids(0)[0];
    CHECK(std::ranges::find(old, id) == old.end());
    const std::map<std::string, int64_t> once{{id, 100}};
    const auto handed_over = [&](bool ended) {
        const auto resolved = combat::ResolveWaitingTotals(game.user, ended);
        CHECK(resolved.size() == 1 && resolved[0].adventure == kAdventureA && resolved[0].eligible && resolved[0].record.id == id);
        CHECK(live.LocalDamage() == once);
        const std::string batch = combat::BatchOf(std::vector<combat::Record>{resolved[0].record}, resolved[0].adventure).dump();
        for (const std::string& other : old) CHECK(batch.find(other) == std::string::npos);
        return resolved;
    };
    handed_over(false); // the game died before the sender had them
    live.Restart();
    const auto resolved = handed_over(true);
    CHECK(combat::ForgetWaitingTotals(game.user, resolved) && combat::ReadWaitingTotals(game.user).empty());
    CHECK(combat::ResolveWaitingTotals(game.user, true).empty() && live.LocalDamage() == once);

    // The save was written and the game died before anything was settled.
    SlotGame crashed = SavedGame(root / "waiting_crashed");
    LiveGame dying(crashed);
    dying.Begin(0, 7, "NEWG");
    dying.Cheat(0);
    dying.KeepTotals(0, 100, kAdventureA);
    dying.Write(0);
    CHECK(crashed.Shown(0) == std::vector<int>{int(kCheat)}); // the launcher, before any settle
    dying.Restart();
    const auto late = combat::ResolveWaitingTotals(crashed.user, true);
    CHECK(crashed.Shown(0) == std::vector<int>{int(kCheat)} && !dying.Waits());
    CHECK(late.size() == 1 && late[0].record.id == crashed.Ids(0)[0] && !late[0].eligible);
}

// A saved character is marked when it gains, not by what its record looks like later.
void TestEvolvingIsNotCheating(const fs::path& root) {
    SlotGame game = SavedGame(root / "evolving");
    LiveGame live(game);
    live.Load(0);
    for (int round = 0; round < 5; ++round) {
        live.Play({0, 1, 2, 3});
        live.Cheat(0);
        CHECK(game.Shown(0) == kOneCheaterShown);
        live.Play({0, 1, 2, 3});
        live.Save(round % 3);
        CHECK(game.Shown(round % 3) == kOneCheaterShown && game.Online() == kOneCheater);
    }
    live.Restart();
    CHECK(game.Shown(0) == kOneCheaterShown && !live.Waits());

    // The cheat left no trace in the record, while the others were played.
    SlotGame traceless = SavedGame(root / "traceless");
    LiveGame quiet(traceless);
    quiet.Load(0);
    quiet.Cheat(2);
    quiet.Play({0, 1, 3});
    quiet.Save(0);
    quiet.Restart();
    CHECK(traceless.Shown(0) == (std::vector<int>{0, 0, int(kCheat), 0}));

    // Which of them gained is unknown: only the local party is, and only until it has marks of its own.
    SlotGame party = SavedGame(root / "party_unknown");
    LiveGame local(party);
    local.Load(0);
    CHECK(local.Mark(local.Native(1), kCheat | kIntegrityUnresolved) == 1);
    CHECK(party.Shown(0) == (std::vector<int>{0, -1, 0, 0}) && StoredFlags(party.user) == kCheat);
}

// Two branches of one playthrough each create a character and number it alike.
void TestRepeatedIdentityIsTheCampaignsOwn(const fs::path& root) {
    SlotGame game = SavedGame(root / "repeated_identity");
    LiveGame live(game);
    live.Load(0);
    live.Save(1);
    live.Load(0);
    live.Create(4, CharacterClass::kSorceress, "BETA", 0);
    live.Save(0);
    live.Save(2);
    live.Load(1);
    live.Save(0);
    live.Load(0);
    live.Create(4, CharacterClass::kSorceress, "ALFA", 0);
    live.Play({4, 4});
    const std::string native = live.Native(4);
    live.Cheat(4);
    live.KeepTotals(4, 30, kAdventureA);
    CHECK(game.Native(2, 4) == native && game.Shown(2) == std::vector<int>(5, 0));
    CHECK(game.Identify(native).id.empty());
    live.Save(0);
    const std::vector<int> cheated{0, 0, 0, 0, int(kCheat)};
    CHECK(game.Ids(0)[4] != game.Ids(2)[4] && game.Shown(0) == cheated && game.Shown(2) == std::vector<int>(5, 0));
    CHECK(game.Identify(native).id == game.Ids(0)[4]);
    const auto resolved = combat::ResolveWaitingTotals(game.user, false);
    CHECK(resolved.size() == 1 && resolved[0].record.id == game.Ids(0)[4]);

    live.Load(2);
    CHECK(game.Identify(native).id == game.Ids(2)[4] && game.Runtime(native) == 0);
    live.Cheat(0);
    CHECK(game.Shown(2) == (std::vector<int>{int(kCheat), 0, 0, 0, 0}));
}

// A campaign is still itself without its first companions, with a few, or with none, and an older save of it is not a New
// Game when the ledger can tell.
void TestCampaignsWithoutFirstCompanions(const fs::path& root) {
    SlotGame veteran(root / "veteran", kUsa);
    veteran.Play([](auto& b) {
        PutCompanions(b, 0, 1, 900, 5);
        PutClock(b, 0, 950, 90000);
        CopySlot(b, 0, 1);
    });
    const std::vector<std::string> ids = veteran.Ids(0);
    LiveGame live(veteran);
    live.Load(0);
    live.Cheat(0);
    CHECK(veteran.Shown(0) == kOneCheaterShown && veteran.Shown(1) == kOneCheaterShown);
    live.Begin(0, 7, "NEWG");
    live.Cheat(0);
    CHECK(veteran.Ids(0) == ids && veteran.Shown(0) == kOneCheaterShown);
    live.Save(0);
    CHECK(veteran.Ids(0).size() == 1 && veteran.Ids(0)[0] != ids[0] && veteran.Shown(0) == std::vector<int>{int(kCheat)} &&
          veteran.Shown(1) == kOneCheaterShown);

    SlotGame alone(root / "no_companions", kUsa);
    alone.Play([](auto& b) { PutClock(b, 0, 0x20, 5000); });
    const std::vector<std::string> solitary = alone.Ids(0);
    LiveGame nobody(alone);
    nobody.Load(0);
    nobody.Cheat(0);
    CHECK(alone.Shown(0) == kOneCheaterShown);
    nobody.Begin(0, 7, "NEWG");
    CHECK(alone.Identify(nobody.Native(0)).id.empty());
    nobody.Save(0);
    CHECK(alone.Ids(0).size() == 1 && alone.Ids(0)[0] != solitary[0] && alone.Shown(0) == std::vector<int>{0});

    const auto early = [](std::vector<uint8_t>& b) {
        PutCompanions(b, 0, 1);
        PutClock(b, 0, 0x20, 10000);
    };
    const auto aged = [](std::vector<uint8_t>& b) {
        PutCompanions(b, 0, 1, 900);
        PutClock(b, 0, 950, 90000);
    };
    // Its DATA slot copy lost the first companions too, but the ledger saw them.
    SlotGame grown = SavedGame(root / "companions_history", 0);
    grown.Play([](auto& b) { CopySlot(b, 0, 1); });
    CHECK(grown.Shown(1) == kOneCheaterShown);
    for (int step = 1; step <= 3; ++step) {
        grown.Play([&](auto& b) {
            PutCompanions(b, 1, 1, 1 + uint32_t(step) * 20);
            PutClock(b, 1, 0x20 + uint32_t(step) * 20, 5000 + uint32_t(step) * 900);
        });
        CHECK(grown.Shown(1) == kOneCheaterShown);
    }
    grown.Play([](auto& b) { NewGame(b, 0, 7, "NEWG"); });
    CHECK(grown.Shown(0) == std::vector<int>{0} && grown.Shown(1) == kOneCheaterShown);

    // Put back by hand, never seen by the ledger: unknown, never clean, for the characters that had marks.
    SlotGame unseen(root / "backup_unseen", kUsa);
    unseen.Play(aged);
    CHECK(unseen.Shown(0) == kFourClean);
    unseen.Cheat(0, 0);
    CHECK(dcp_character_integrity_recover(unseen.user.string().c_str()) == 1);
    unseen.Play(early);
    CHECK(unseen.Shown(0) == (std::vector<int>{-1, 0, 0, 0}));
    CHECK(IntegrityLine(unseen.user).find("possibly an earlier state of a marked character") != std::string::npos);

    // The launcher replaced it before, so the ledger knows these bytes.
    SlotGame known(root / "backup_known", kUsa);
    known.Play(early);
    const std::vector<std::string> same = known.Ids(0);
    const std::vector<uint8_t> backup = ReadFile(SaveFile(known.user, kUsa));
    std::vector<uint8_t> later = backup;
    aged(later);
    PutU32(later, 0, SaveCrc32(later));
    {
        const SaveEdit open = OpenEdit(known.user);
        CHECK(character_sync::PrepareReplacement(known.user, open.save(), later, true));
    }
    WriteFile(SaveFile(known.user, kUsa), later);
    CHECK(known.Ids(0) == same);
    known.Cheat(0, 0);
    CHECK(dcp_character_integrity_recover(known.user.string().c_str()) == 1);
    WriteFile(SaveFile(known.user, kUsa), backup);
    CHECK(known.Ids(0) == same && known.Shown(0) == kOneCheaterShown);
}

void TestLiveCampaignGenerations(const fs::path& root) {
    SlotGame game = SavedGame(root / "generations");
    LiveGame live(game);
    char token[33] = "x";
    CHECK(dcp_live_campaign(token, sizeof(token)) == 0 && !token[0]);
    CHECK(live.Mark(live.game.Native(0, 0), kCheat) == 0); // no campaign: nothing is recorded under nobody
    CHECK(!character_sync::ObserveLiveCampaign(std::vector<uint8_t>(16), 0));
    CHECK(!character_sync::ObserveLiveCampaign(std::vector<uint8_t>(character_sync::kLivePlayDataSize), 0));
    CHECK(character_sync::LiveGeneration().empty());

    CHECK(live.Load(0));
    const std::string first = character_sync::LiveGeneration();
    CHECK(dcp_live_campaign(token, sizeof(token)) == 1 && first == token && first.size() == 32);
    for (int step = 1; step <= 6; ++step) {
        PutCompanions(live.memory, 0, 1, 1 + uint32_t(step) * 20);
        PutClock(live.memory, 0, 0x20 + uint32_t(step) * 20, 5000 + uint32_t(step) * 900);
        CHECK(!live.Frame() && character_sync::LiveGeneration() == first);
    }
    // Loading an older save of the same campaign is another run of it.
    PutClock(live.memory, 0, 0x20, 4000);
    CHECK(live.Frame() && character_sync::LiveGeneration() != first);
    CHECK(character_sync::KnownCampaign(first).has_value() && !character_sync::KnownCampaign("").has_value());

    const character_sync::Campaign campaign = character_sync::LiveCampaign().value();
    const character_sync::Campaign read = character_sync::ReadCampaign(character_sync::StoreCampaign(campaign));
    CHECK(read.generation == campaign.generation && read.data_slot == campaign.data_slot && read.play_time == campaign.play_time &&
          read.players == campaign.players && read.playthrough.companions == campaign.playthrough.companions);
}

void Rename(std::vector<uint8_t>& bytes, int slot, int index, const char* name) {
    std::memcpy(bytes.data() + RecordBase(slot, index) + kCharName, name, 4);
    std::memcpy(bytes.data() + RecordBase(slot, index) + kCharNameSecond, name, 4);
}

std::vector<int> Sorted(std::vector<int> values) {
    std::ranges::sort(values);
    return values;
}

std::string AdventureId(int number) {
    char text[33];
    std::snprintf(text, sizeof(text), "%032x", number);
    return text;
}

// The Editor and the Saves page, the Online page and the Leaderboards sync, the running game and the local records all
// say the same about the characters of these DATA slots.
void AgreeEverywhere(const SlotGame& game, const std::vector<int>& expected, std::initializer_list<int> slots) {
    static int adventure = 0;
    std::vector<int> online;
    for (const auto& [name, integrity] : game.Online()) online.push_back(integrity);
    CHECK(Sorted(online) == Sorted(expected));
    combat::Adventure interval;
    interval.publishing = true;
    for (const int slot : slots) {
        const std::vector<std::string> ids = game.Ids(slot);
        CHECK(game.Shown(slot) == expected && ids.size() == expected.size());
        for (size_t i = 0; i < expected.size() && i < ids.size(); ++i) {
            const std::string native = game.Native(slot, int(i));
            const character_sync::RuntimeIdentity identity = game.Identify(native);
            CHECK(!identity.ambiguous && identity.id == ids[i] && game.Runtime(native) == expected[i]);
            CHECK(combat::Eligible(interval, game.Runtime(native)) == (expected[i] == 0));
            combat::Record record{identity.id, int(CharacterClass::kFighter), {}};
            combat::At(record.totals, combat::Metric::kTotalDamage) = 1;
            CHECK(combat::AddLocalRecords(game.user, std::span(&record, 1), AdventureId(++adventure)) == combat::Saved::kSaved);
        }
    }
    CHECK(combat::ReadLocalRecords(game.user).size() == expected.size());
}

// CHARACTER-INTEGRITY-AUTOMATED-COVERAGE-E7B4D9: names are not identities. A character renamed in one copy, played on, and
// saved again is the same character everywhere, and no rename moves a mark to another character or takes it away.
void TestRenamesNeverMoveAMark(const fs::path& root) {
    SlotGame game(root / "renames", kUsa);
    const std::vector<std::string> ids = game.Ids(0);
    game.Cheat(0, 0);
    game.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
    AgreeEverywhere(game, kOneCheaterShown, {0, 1});

    game.Play([](auto& b) { Rename(b, 1, 0, "ZED1"); });
    AgreeEverywhere(game, kOneCheaterShown, {0, 1});
    game.Play([](auto& b) {
        SlotGame::Progress(b, 1, 0);
        Rename(b, 1, 0, "ZED2");
    });
    AgreeEverywhere(game, kOneCheaterShown, {0, 1});
    CHECK(game.Ids(0) == ids && game.Ids(1) == ids);

    // The renamed and advanced copy saved to a third DATA slot is the same character, not a clean new one.
    game.Play([](auto& b) { SlotGame::SaveAs(b, 1, 2); });
    CHECK(game.Ids(2) == ids);
    AgreeEverywhere(game, kOneCheaterShown, {0, 1, 2});

    // Two characters swap names everywhere: each keeps its own mark.
    game.Play([](auto& b) {
        for (const int slot : {0, 1, 2}) {
            Rename(b, slot, 0, "MAGE");
            Rename(b, slot, 1, "HERO");
        }
    });
    AgreeEverywhere(game, kOneCheaterShown, {0, 1, 2});
    CHECK(game.Ids(0) == ids && game.Ids(2) == ids);

    // A mark given to the other character after the renames reaches only it.
    game.Cheat(2, 1);
    AgreeEverywhere(game, (std::vector<int>{int(kCheat), int(kCheat), 0, 0}), {0, 1, 2});
}

// DCP-RKN2S3: four characters, one of them used cheats. The player saves to another DATA slot, loads it, renames, plays,
// overwrites the others and restarts, again and again. Every consumer says the same at every step.
void TestPlayerReportSequence(const fs::path& root) {
    for (const char* title : {"CUSA10454", "CUSA07001", "CUSA10209", "CUSA10487"}) {
        SlotGame game(root / (std::string("report_") + title), {title, "SAVEDATA00"});
        const std::vector<std::string> ids = game.Ids(0);
        game.Cheat(0, 0);
        AgreeEverywhere(game, kOneCheaterShown, {0});
        for (int round = 0; round < 3; ++round) {
            game.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
            AgreeEverywhere(game, kOneCheaterShown, {0, 1});
            const std::string name = "MAG" + std::to_string(round);
            game.Play([&](auto& b) {
                Rename(b, 1, 1, name.c_str());
                for (int i = 0; i < 4; ++i) SlotGame::Progress(b, 1, i);
            });
            AgreeEverywhere(game, kOneCheaterShown, {0, 1});
            game.Play([](auto& b) { SlotGame::SaveAs(b, 1, 2); });
            AgreeEverywhere(game, kOneCheaterShown, {0, 1, 2});
            game.Play([](auto& b) { SlotGame::SaveAs(b, 2, 0); });
            AgreeEverywhere(game, kOneCheaterShown, {0, 1, 2});
            CHECK(dcp_character_integrity_recover(game.user.string().c_str()) == 1);
            CHECK(game.Ids(0) == ids && game.Ids(1) == ids && game.Ids(2) == ids);
        }
    }

    // What no record can prove stays Unknown for every consumer.
    const fs::path user = root / "report_unknown";
    fs::remove_all(user);
    std::vector<uint8_t> bytes = MakeSave();
    PutCharacter(bytes, 1, 0, CharacterClass::kFighter, 0x21, "TWIN");
    bytes[RecordBase(1, 0) + 0x300] = 7;
    PutU32(bytes, 0, SaveCrc32(bytes));
    WriteFile(SaveFile(user, kUsa), bytes);
    const std::string native = ScopeOf(SaveModel::FromBytes(bytes), 0, 0);
    const char* names[] = {native.c_str()};
    CHECK(dcp_character_integrity_mark(user.string().c_str(), "CUSA10454", "SAVEDATA00", names, 1, kCheat) == 1);
    const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(user);
    CHECK(snapshot.characters.size() == 2 && std::ranges::all_of(snapshot.characters, [](const auto& c) { return c.integrity == -1; }));
    CHECK(ShownAt(user, 0) == std::vector<int>{-1} && ShownAt(user, 1) == std::vector<int>{-1});
    CHECK(dcp_character_integrity(user.string().c_str(), "CUSA10454", "SAVEDATA00", native.c_str()) == -1);
    CHECK(combat::CharacterIneligibleReason(-1) != nullptr);
}

// A writer that dies, a file cut short and a store another process holds: no mark is lost and none is replaced by Clean.
void TestInterruptedPersistence(const fs::path& root) {
    SlotGame game(root / "interrupted", kUsa);
    game.Cheat(0, 0);
    game.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
    AgreeEverywhere(game, kOneCheaterShown, {0, 1});
    const fs::path store = CharacterIntegrityStorePath(game.user);
    const fs::path ledger = game.user / "character_lineage.json";
    const std::vector<uint8_t> marks = ReadFile(store), lineage = ReadFile(ledger);
    CHECK(!marks.empty() && !lineage.empty());

    for (const fs::path& file : {store, ledger}) {
        const std::vector<uint8_t> partial(marks.begin(), marks.begin() + std::ptrdiff_t(marks.size() / 2));
        WriteFile(fs::path(file.string() + ".tmp1234"), partial);
        WriteFile(fs::path(file.string() + ".tmp"), partial);
    }
    AgreeEverywhere(game, kOneCheaterShown, {0, 1});
    game.Cheat(1, 3);
    const std::vector<int> two{int(kCheat), 0, 0, int(kCheat)};
    AgreeEverywhere(game, two, {0, 1});

    const std::vector<uint8_t> marks_now = ReadFile(store), lineage_now = ReadFile(ledger);
    WriteFile(ledger, std::vector<uint8_t>(lineage_now.begin(), lineage_now.begin() + std::ptrdiff_t(lineage_now.size() / 2)));
    const std::string native = game.Native(0, 0);
    CHECK(!character_sync::ReadSnapshot(game.user).complete);
    CHECK(game.Shown(0) == std::vector<int>(4, -1) && game.Identify(native).id.empty() && game.Runtime(native) == -1);
    CHECK(ReadFile(store) == marks_now);
    WriteFile(ledger, lineage_now);
    AgreeEverywhere(game, two, {0, 1});

    WriteFile(store, std::vector<uint8_t>(marks_now.begin(), marks_now.begin() + std::ptrdiff_t(marks_now.size() / 2)));
    CHECK(std::ranges::none_of(game.Shown(0), [](int value) { return value == 0; }));
    CHECK(game.Runtime(native) != 0);
    WriteFile(store, marks_now);
    AgreeEverywhere(game, two, {0, 1});

    // The store is held by another process: the mark fails, nothing changes, and the next try succeeds.
    const std::string other = game.Native(0, 2);
    const char* names[] = {other.c_str()};
    int busy = 1;
    CHECK(WithCharacterFileLock(store, [&] {
        busy = dcp_character_integrity_mark(game.user.string().c_str(), "CUSA10454", "SAVEDATA00", names, 1, kCheat);
        return true;
    }));
    CHECK(busy == 0 && ReadFile(store) == marks_now);
    AgreeEverywhere(game, two, {0, 1});
    CHECK(dcp_character_integrity_mark(game.user.string().c_str(), "CUSA10454", "SAVEDATA00", names, 1, kCheat) == 1);
    AgreeEverywhere(game, (std::vector<int>{int(kCheat), 0, int(kCheat), int(kCheat)}), {0, 1});
}

// A Tower of Mirages run is one adventure per floor. Whatever the character's integrity, its totals are kept locally once,
// and only the clean character's reach the batch that is sent.
void TestFloorsRankByEachCharactersIntegrity(const fs::path& root) {
    SlotGame game = PlaythroughGame(root / "floors", kUsa);
    const std::vector<std::string> ids = game.Ids(0);
    CHECK(MarkIntegrityScopes(game.user, kUsa, std::vector<std::string>{ids[3]}, kIntegrityUnresolved | kIntegrityUnattributed) ==
          MarkResult::kMarked);
    const std::vector<int> expected{int(kCheat), int(kEditor), 0, -1};
    CHECK(game.Shown(0) == expected);
    combat::Adventure interval;
    interval.publishing = true;
    constexpr int kFloors = 3;
    for (int floor = 1; floor <= kFloors; ++floor) {
        std::vector<combat::Record> records, ranked;
        for (int index = 0; index < 4; ++index) {
            const std::string native = game.Native(0, index);
            const character_sync::RuntimeIdentity identity = game.Identify(native);
            CHECK(!identity.ambiguous && identity.id == ids[size_t(index)]);
            combat::Record record{identity.id, int(CharacterClass::kFighter), {}};
            combat::At(record.totals, combat::Metric::kTotalDamage) = floor * 10 + index;
            records.push_back(record);
            if (combat::Eligible(interval, game.Runtime(native))) ranked.push_back(record);
        }
        const std::string adventure = AdventureId(floor);
        CHECK(combat::AddLocalRecords(game.user, records, adventure) == combat::Saved::kSaved);
        CHECK(combat::AddLocalRecords(game.user, records, adventure) == combat::Saved::kAlreadySaved);
        CHECK(ranked.size() == 1 && ranked[0].id == ids[2]);
        const net::Json batch = combat::BatchOf(ranked, adventure);
        CHECK(batch["characters"].items().size() == 1 && batch["characters"].items()[0]["id"].as_string() == ids[2]);
        const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(game.user);
        const auto sent = std::ranges::find(snapshot.characters, ids[2], &character_sync::Character::id);
        CHECK(snapshot.complete && sent != snapshot.characters.end() && sent->integrity == 0);
        game.Play([](auto& b) { for (int i = 0; i < 4; ++i) SlotGame::Progress(b, 0, i); });
        CHECK(dcp_character_integrity_recover(game.user.string().c_str()) == 1);
    }
    std::map<std::string, int64_t> damage;
    for (const combat::Record& record : combat::ReadLocalRecords(game.user))
        damage[record.id] = combat::At(record.totals, combat::Metric::kTotalDamage).value_or(0);
    CHECK(damage.size() == 4);
    for (int index = 0; index < 4; ++index) CHECK(damage[ids[size_t(index)]] == 60 + kFloors * index);
    CHECK(game.Shown(0) == expected);
}

void ClearSlot(std::vector<uint8_t>& b, int slot) {
    for (int i = 0; i < int(kCharacterCount); ++i) {
        std::memset(b.data() + RecordBase(slot, i) + 0xD0, 0, kCharacterStride);
        PutU32(b, RecordBase(slot, i), kEmptyRecordFill);
    }
}

// The marked character is never Clean in the slot, and the three others are.
void CheaterNeverClean(const SlotGame& game, std::initializer_list<int> slots) {
    for (const int slot : slots) {
        const std::vector<int> shown = game.Shown(slot);
        CHECK_DETAIL(shown.size() == 4 && shown[0] != 0, Describe(game, slot, game.Ids(slot), {-1, 0, 0, 0}));
        for (size_t i = 1; i < shown.size(); ++i) CHECK_DETAIL(shown[i] == 0, Describe(game, slot, game.Ids(slot), {-1, 0, 0, 0}));
        CHECK(game.Runtime(game.Native(slot, 0)) != 0);
    }
}

// CHARACTER-INTEGRITY-COMPLETE-COVERAGE-F3A8C7: the first read of a save sees only the final state. A name, or a record,
// that is the same is not proof of one character: a mark is never lost, and no other character is given it.
void TestRenamesWithoutHistory(const fs::path& root) {
    // With the playthrough proven by the companions both DATA slots hold, a copy renamed and advanced in one write is still
    // its character, and every mark stays where it was. Without that proof no record says which character it is: it is
    // Unknown, never Clean, and the marked character is not Clean either.
    for (const bool proven : {true, false}) {
        const auto copy = [proven](std::vector<uint8_t>& b, int to) {
            if (proven) CopySlot(b, 0, to);
            else SlotGame::SaveAs(b, 0, to);
        };
        {
            SlotGame game(root / (proven ? "cold_copy_proven" : "cold_copy"), kUsa);
            if (proven) game.Play([](auto& b) { PutCompanions(b, 0, 1); });
            const std::vector<std::string> ids = game.Ids(0);
            game.Cheat(0, 0);
            std::vector<int> expected{int(kCheat), 0, 0, 0};
            if (proven) {
                CHECK(MarkIntegrityScopes(game.user, kUsa, std::vector<std::string>{ids[1]}, kEditor) == MarkResult::kMarked);
                CHECK(dcp_character_integrity_recover(game.user.string().c_str()) == 1);
                expected[1] = int(kEditor);
            }
            const int renamed = proven ? 4 : 1;
            game.Play([&](auto& b) {
                copy(b, 1);
                for (int i = 0; i < renamed; ++i) {
                    Rename(b, 1, i, ("RN" + std::to_string(i) + "X").c_str());
                    SlotGame::Progress(b, 1, i);
                }
            });
            if (proven) {
                CHECK_DETAIL(game.Ids(1) == ids && game.Shown(0) == expected && game.Shown(1) == expected, Describe(game, 1, ids, expected));
                CHECK(Synced(game.user, ids) == expected);
                for (int i = 0; i < 4; ++i) CHECK(game.Runtime(game.Native(1, i)) == expected[size_t(i)]);
            } else {
                CheaterNeverClean(game, {0, 1});
            }
        }
        {
            SlotGame game(root / (proven ? "cold_diverged_proven" : "cold_diverged"), kUsa);
            if (proven) game.Play([](auto& b) { PutCompanions(b, 0, 1); });
            const std::vector<std::string> ids = game.Ids(0);
            game.Cheat(0, 0);
            game.Play([&](auto& b) {
                copy(b, 1);
                copy(b, 2);
                Rename(b, 1, 0, "AAAA");
                SlotGame::Progress(b, 1, 0);
                Rename(b, 2, 0, "BBBB");
                SlotGame::Progress(b, 2, 0);
                SlotGame::Progress(b, 2, 0);
                Rename(b, 2, 2, "CCCC");
            });
            if (proven) {
                CHECK_DETAIL(game.Ids(1) == ids, Describe(game, 1, ids, kOneCheaterShown));
                CHECK_DETAIL(game.Ids(2) == ids, Describe(game, 2, ids, kOneCheaterShown));
                for (const int slot : {0, 1, 2})
                    CHECK_DETAIL(game.Shown(slot) == kOneCheaterShown, Describe(game, slot, ids, kOneCheaterShown));
            } else {
                CheaterNeverClean(game, {0, 1, 2});
            }
        }
    }
    {
        // Names swapped in the copy only, in one write: the records prove which is which.
        SlotGame game(root / "cold_swap", kUsa);
        const std::vector<std::string> ids = game.Ids(0);
        game.Cheat(0, 0);
        game.Play([](auto& b) {
            SlotGame::SaveAs(b, 0, 1);
            Rename(b, 1, 0, "MAGE");
            Rename(b, 1, 1, "HERO");
        });
        CHECK(game.Ids(1) == ids);
        CHECK(game.Shown(0) == kOneCheaterShown && game.Shown(1) == kOneCheaterShown);
        CHECK(Synced(game.user, ids) == kOneCheaterShown);
    }
    {
        // A marked character renamed again and again, each time played on. Its copy is proven by the playthrough both DATA
        // slots hold, or by the read the game makes after every save; with neither it is never Clean.
        for (const char* proof : {"playthrough", "observed", "none"}) {
            const bool companions = std::string(proof) == "playthrough", observed = std::string(proof) == "observed";
            SlotGame game(root / (std::string("renamed_often_") + proof), kUsa);
            if (companions) game.Play([](auto& b) { PutCompanions(b, 0, 1); });
            const std::vector<std::string> ids = game.Ids(0);
            game.Cheat(0, 0);
            game.Play([&](auto& b) {
                if (companions) CopySlot(b, 0, 1);
                else SlotGame::SaveAs(b, 0, 1);
            });
            if (observed) CHECK(dcp_character_integrity_settle(game.user.string().c_str(), "CUSA10454", "SAVEDATA00") == 1);
            const auto same_character = [&] {
                if (!companions && !observed) return CheaterNeverClean(game, {0, 1});
                for (const int slot : {0, 1})
                    CHECK_DETAIL(game.Shown(slot) == kOneCheaterShown && game.Ids(slot) == ids, Describe(game, slot, ids, kOneCheaterShown));
            };
            for (int round = 0; round < 6; ++round) {
                const std::string name = "NAM" + std::to_string(round);
                game.Play([&](auto& b) {
                    Rename(b, 1, 0, name.c_str());
                    SlotGame::Progress(b, 1, 0);
                });
                same_character();
            }
            // Back to the first name, with the other slot untouched.
            game.Play([](auto& b) { Rename(b, 1, 0, "HERO"); });
            same_character();
        }
    }
    {
        // The original is deleted after Save As: the copy is the character, with its mark, whether the copy was seen or not.
        for (const bool seen : {true, false}) {
            SlotGame game(root / (seen ? "deleted_seen" : "deleted_unseen"), kUsa);
            const std::vector<std::string> ids = game.Ids(0);
            game.Cheat(0, 0);
            game.Play([&](auto& b) {
                SlotGame::SaveAs(b, 0, 1);
                if (!seen) ClearSlot(b, 0);
            });
            if (seen) {
                CHECK(game.Shown(1) == kOneCheaterShown);
                game.Play([](auto& b) { ClearSlot(b, 0); });
            }
            CHECK(game.Shown(1) == kOneCheaterShown);
            if (seen) CHECK(game.Ids(1) == ids);
            CHECK(game.Runtime(game.Native(1, 0)) == int(kCheat));
            CHECK(game.Runtime(game.Native(1, 1)) == 0);
        }
    }
    {
        // Restart with no ledger: the marks no longer say which character they are for, so every one the save holds is
        // Unknown, whether a read or a launcher write starts the new ledger. A later character, and a save with no marks,
        // are Clean.
        const std::vector<int> unknown(4, -1);
        for (const bool replaced : {false, true}) {
            SlotGame game(root / (replaced ? "restart_replaced" : "restart"), kUsa);
            game.Cheat(0, 0);
            game.Play([](auto& b) { SlotGame::SaveAs(b, 0, 1); });
            CHECK_DETAIL(game.Shown(1) == kOneCheaterShown, Describe(game, 1, game.Ids(0), kOneCheaterShown));
            const fs::path ledger = game.user / "character_lineage.json";
            CHECK(fs::exists(ledger) && ledger.parent_path() == game.user);
            fs::remove(ledger);
            if (replaced) {
                const std::vector<DiscoveredSave> saves = DiscoverSaves(game.user, "");
                std::vector<uint8_t> after = ReadFile(SaveFile(game.user, kUsa));
                SlotGame::Progress(after, 0, 1);
                PutU32(after, 0, SaveCrc32(after));
                CHECK(saves.size() == 1 && character_sync::PrepareReplacement(game.user, saves.front(), after));
                game.Play([](auto& b) { SlotGame::Progress(b, 0, 1); });
            }
            for (int read = 0; read < 2; ++read)
                for (const int slot : {0, 1}) CHECK_DETAIL(game.Shown(slot) == unknown, Describe(game, slot, game.Ids(0), unknown));
            CHECK(game.Runtime(game.Native(1, 0)) == -1 && Synced(game.user, game.Ids(0)) == unknown);
            game.Play([](auto& b) {
                PutCharacter(b, 0, 4, CharacterClass::kWizard, 0xE1, "NEWB");
                PutNative(b, 0, 4, 0x21, 0);
            });
            const std::vector<int> with_newcomer{-1, -1, -1, -1, 0};
            CHECK_DETAIL(game.Shown(0) == with_newcomer, Describe(game, 0, game.Ids(0), with_newcomer));
        }
        SlotGame clean(root / "restart_clean", kUsa);
        CHECK(clean.Ids(0).size() == 4 && fs::remove(clean.user / "character_lineage.json"));
        CHECK_DETAIL(clean.Shown(0) == std::vector<int>(4, 0), Describe(clean, 0, clean.Ids(0), std::vector<int>(4, 0)));
        CHECK(!fs::exists(CharacterIntegrityStorePath(clean.user)));
    }
    {
        // Another character with the same name, and another with the same record, are not the marked one.
        SlotGame game(root / "independent", kUsa);
        game.Cheat(0, 0);
        game.Play([](auto& b) {
            PutCharacter(b, 1, 0, CharacterClass::kFighter, 0x21, "HERO");
            PutNative(b, 1, 0, 0x300, 1);
            std::memcpy(b.data() + RecordBase(1, 1), b.data() + RecordBase(0, 0), kCharacterStride);
            PutNative(b, 1, 1, 0x301, 1);
        });
        const std::vector<std::string> first = game.Ids(0), second = game.Ids(1);
        CHECK(first.size() == 4 && second.size() == 2);
        for (const std::string& id : second) CHECK(std::ranges::find(first, id) == first.end());
        CHECK(game.Shown(0) == kOneCheaterShown);
        CHECK(game.Shown(1) == std::vector<int>({0, 0}));
    }
    {
        // The same identity and the same name in a played-on slot of no known playthrough is not the marked character either.
        SlotGame game(root / "same_name_other_record", kUsa);
        game.Cheat(0, 0);
        game.Play([](auto& b) {
            PutCharacter(b, 1, 0, CharacterClass::kFighter, 0x21, "HERO");
            PutNative(b, 1, 0, 0x1D, 1);
            b[RecordBase(1, 0) + 0x300] = 9;
            b[RecordBase(1, 0) + kCharLevel] = 30;
        });
        const std::vector<std::string> first = game.Ids(0), second = game.Ids(1);
        CHECK(second.size() == 1 && std::ranges::find(first, second[0]) == first.end());
        CHECK(game.Shown(1)[0] != int(kCheat));
        CHECK(game.Shown(0)[0] != 0);
    }
}

std::string TextOf(const boss_telemetry::Delivery& delivery) {
    std::string text = std::to_string(delivery.results.size()) + " result(s)";
    for (const auto& result : delivery.results)
        text += " [" + result.id + ' ' + result.status + (result.reason.empty() ? "" : '/' + result.reason) + ']';
    return delivery.error.empty() ? text : text + ", error: " + delivery.error;
}

std::string TextOf(const std::map<std::string, int64_t>& totals) {
    std::string text;
    for (const auto& [id, total] : totals) text += ' ' + id.substr(0, 9) + '=' + std::to_string(total);
    return text.empty() ? " nothing" : text;
}

// The lobby side of a Tower of Mirages run. With a development lobby (server/lobby/local/server.js) every request is
// answered by the Worker's own code; without one a small model of the Worker's rules answers, and only the sender, the
// serializers and the queue are exercised.
struct TowerNetwork {
    std::string url;
    net::Identity identity;
    fs::path user;
    int refuse = 0, lose_answers = 0;
    bool skip_characters = false;
    std::function<void(character_sync::Snapshot&)> reported_as; // what another build would have told the lobby
    int64_t offline_cleared = 0;
    std::set<std::string> offline_seen;
    std::map<std::string, int> offline_characters;
    std::map<std::string, int64_t> offline_totals;

    net::Json Hello() const { return net::hello_body(identity, "Tower", "CUSA10454-1.00", false); }
    std::string Account() const { return std::to_string(identity.account); }

    bool SyncCharacters(net::LobbySession* session, std::string* why) {
        character_sync::Snapshot snapshot = character_sync::ReadSnapshot(user);
        if (!snapshot.complete || snapshot.characters.empty()) return true;
        if (reported_as) reported_as(snapshot);
        const net::Json body = character_sync::BodyOf(snapshot);
        const std::string signature = character_sync::Signature(body);
        if (character_sync::ReadSent(user, Account()) == signature) return true;
        if (session) {
            std::string code;
            if (!session->call("leaderboards.characters", body, &code)) {
                *why = "characters " + code;
                return false;
            }
        } else {
            for (const net::Json& c : body["characters"].items()) {
                const int told = c.has("integrity") && c["integrity"].is_number() ? int(c["integrity"].as_int()) : -1;
                int& known = offline_characters[c["id"].as_string()];
                known = known > 0 ? known | std::max(told, 0) : told;
            }
        }
        return character_sync::WriteSent(user, Account(), signature);
    }

    boss_telemetry::Delivery Offline(const std::vector<net::Json>& events) {
        boss_telemetry::Delivery out;
        for (const net::Json& event : events) {
            const std::string& id = event["id"].as_string();
            if (!event["publish"].as_bool()) {
                out.results.push_back({id, "rejected", "batch"});
                continue;
            }
            if (offline_seen.contains(id)) {
                out.results.push_back({id, "duplicate", ""});
                continue;
            }
            bool known = true, clean = true;
            for (const net::Json& c : event["characters"].items()) {
                const auto it = offline_characters.find(c["id"].as_string());
                known &= it != offline_characters.end();
                clean &= it != offline_characters.end() && it->second == 0;
            }
            if (!known) continue;
            if (!clean) {
                out.results.push_back({id, "rejected", "integrity"});
                continue;
            }
            offline_seen.insert(id);
            for (const net::Json& c : event["characters"].items())
                offline_totals[c["id"].as_string()] += std::stoll(c["total_damage"].as_string());
            out.results.push_back({id, "accepted", ""});
        }
        return out;
    }

    void OfflineStages(const std::vector<net::Json>& stages, boss_telemetry::Delivery* out) {
        for (const net::Json& stage : stages) {
            const std::string& id = stage["id"].as_string();
            const bool seen = !offline_seen.insert(id).second;
            const bool clean = stage["eligible"].as_bool() && stage["integrity"].is_number() && stage["integrity"].as_int() == 0;
            offline_cleared += !seen && clean && stage["publish"].as_bool() && stage["outcome"].as_string() == "clear";
            out->results.push_back({id, seen ? "duplicate" : "accepted", ""});
        }
    }

    static bool Report(net::LobbySession& session, const char* op, const std::vector<net::Json>& events, boss_telemetry::Delivery* out) {
        if (events.empty()) return true;
        net::Json list = net::Json::Array();
        for (const net::Json& event : events) list.push(event);
        net::Json body = net::Json::Object();
        body.set("events", std::move(list));
        std::string code;
        const std::optional<net::Json> answer = session.call(op, std::move(body), &code);
        if (!answer) {
            out->error = std::string(op) + ' ' + code;
            return false;
        }
        for (const net::Json& result : (*answer)["results"].items()) {
            const std::string& status = result["status"].as_string();
            if (status == "accepted" || status == "duplicate" || status == "rejected")
                out->results.push_back({result["id"].as_string(), status, result["reason"].as_string()});
        }
        return true;
    }

    boss_telemetry::Delivery Send(const std::vector<net::Json>& events) {
        boss_telemetry::Delivery out;
        if (refuse > 0) {
            --refuse;
            out.error = "connection refused";
            return out;
        }
        net::LobbySession session;
        net::Json reply;
        const bool live = !url.empty();
        if (live && !session.open(url, Hello(), &reply, &out.error)) return out;
        if (!skip_characters && !SyncCharacters(live ? &session : nullptr, &out.error)) return out;
        std::vector<net::Json> stages, batches;
        for (const net::Json& event : events) (event["kind"].as_string() == "stage" ? stages : batches).push_back(event);
        if (live) {
            if (!Report(session, "boss.report", stages, &out) || !Report(session, "leaderboards.combat", batches, &out)) return out;
        } else {
            out = Offline(batches);
            OfflineStages(stages, &out);
        }
        if (lose_answers > 0) {
            --lose_answers;
            out.results.clear();
            out.error = "connection lost before the answer";
            return out;
        }
        if (!out.results.empty()) out.kind = boss_telemetry::Delivery::Kind::kAnswered;
        else out.error = "combat character records are waiting for save synchronization";
        return out;
    }

    net::Json Ask(const char* op, net::Json body = net::Json::Object()) const {
        net::LobbySession session;
        net::Json reply;
        std::string error, code;
        CHECK(session.open(url, Hello(), &reply, &error));
        const std::optional<net::Json> answer = session.call(op, std::move(body), &code);
        CHECK_DETAIL(answer.has_value(), std::string("  ") + op + ": " + code);
        return answer.value_or(net::Json());
    }

    // Total Damage the lobby holds for each character of this account.
    std::map<std::string, int64_t> Recorded() {
        if (url.empty()) return offline_totals;
        std::map<std::string, int64_t> out;
        const net::Json me = Ask("leaderboards.me");
        for (const net::Json& row : me["combat"].items())
            if (row["total_damage"].is_string()) out[row["id"].as_string()] = std::stoll(row["total_damage"].as_string());
        return out;
    }

    // The lobby's own clock: a board computed from this moment on holds every result it answered before.
    int64_t Time() const {
        net::LobbySession session;
        net::Json reply;
        std::string error;
        CHECK(session.open(url, Hello(), &reply, &error));
        return reply["time"].as_int();
    }

    // The lobby serves a board from a cache for a few seconds, so a read can be older than a result it already counted.
    net::Json Board(const std::string& name, int64_t since) const {
        net::Json query = net::Json::Object();
        query.set("board", name);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        net::Json answer = Ask("leaderboards.rankings", query);
        while (answer["updated"].as_int() < since && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            answer = Ask("leaderboards.rankings", query);
        }
        CHECK_DETAIL(since > 0 && answer["updated"].as_int() >= since,
                     "  board " + name + " computed at " + std::to_string(answer["updated"].as_int()) + ", expected from " + std::to_string(since));
        return answer;
    }

    int64_t StagesCleared() const {
        return url.empty() ? offline_cleared : Ask("leaderboards.me")["players"]["stages_cleared"].as_int();
    }
};

struct TowerFrame {
    int act, round;
    bool seats;
};

// One floor of the Tower, played through the scene steps and ended as a cleared stage: every character of the save is
// recorded locally, the eligible ones are published.
int ClassOfCharacter(const fs::path& user, const std::string& id) {
    const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(user);
    const auto found = std::ranges::find(snapshot.characters, id, &character_sync::Character::id);
    CHECK(found != snapshot.characters.end());
    return found == snapshot.characters.end() ? -1 : found->klass;
}

net::Json ClimbFloor(SlotGame& game, boss_telemetry::Sender& sender, int floor, int characters, std::vector<std::string>* published) {
    constexpr int kTower = dcp::bosstrace::kRandomDungeonRound;
    bool open = false;
    std::vector<combat::SceneStep> steps;
    for (const TowerFrame frame : {TowerFrame{0, kTower, true}, {1, kTower, true}, {1, kTower, true}, {5, kTower, true}, {5, kTower, true}}) {
        const combat::SceneStep step = combat::StepOf(frame.act, frame.round, open, frame.seats);
        if (step == combat::SceneStep::kOpen) open = true;
        else if (step != combat::SceneStep::kNone && step != combat::SceneStep::kContinue) open = false;
        if (step != combat::SceneStep::kNone && step != combat::SceneStep::kContinue) steps.push_back(step);
    }
    CHECK((steps == std::vector{combat::SceneStep::kOpen, combat::SceneStep::kFinishStage}));
    CHECK(combat::StageEndOf(0) == combat::StageEnd::kCleared);

    combat::Adventure interval;
    interval.publishing = true;
    std::vector<combat::Record> records, ranked;
    for (int index = 0; index < characters; ++index) {
        const std::string native = game.Native(0, index);
        const character_sync::RuntimeIdentity identity = game.Identify(native);
        CHECK(!identity.ambiguous && !identity.id.empty());
        combat::Record record{identity.id, ClassOfCharacter(game.user, identity.id), {}};
        for (const combat::Metric metric : combat::kMetrics) combat::At(record.totals, metric) = floor * 100 + index;
        records.push_back(record);
        if (combat::Eligible(interval, game.Runtime(native))) ranked.push_back(record);
    }
    const std::string adventure = AdventureId(0x700 + floor);
    CHECK(combat::AddLocalRecords(game.user, records, adventure) == combat::Saved::kSaved);
    const net::Json batch = combat::BatchOf(ranked, adventure);
    sender.Publish(batch);
    if (published) published->push_back(adventure);
    return batch;
}

// CHARACTER-INTEGRITY-COMPLETE-COVERAGE-F3A8C7: the Tower of Mirages from the scene to the ranking. The queue, the sender,
// BatchOf and the character snapshot are the game's own; a refused connection, a lost answer, a character the lobby does
// not know yet and a restart each leave every floor counted once.
void TestTowerOfMirages(const fs::path& root, const char* url) {
    using boss_telemetry::Consent;
    SlotGame game = PlaythroughGame(root / (*url ? "tower_worker" : "tower_model"), kUsa);
    std::vector<std::string> ids = game.Ids(0);
    CHECK(MarkIntegrityScopes(game.user, kUsa, std::vector<std::string>{ids[3]}, kIntegrityUnresolved | kIntegrityUnattributed) ==
          MarkResult::kMarked);
    CHECK(game.Shown(0) == (std::vector<int>{int(kCheat), int(kEditor), 0, -1}));

    TowerNetwork network;
    network.url = url;
    network.user = game.user;
    network.identity = net::load_identity(game.user);
    CHECK(network.identity.ok());
    uint64_t now = 100000;
    const fs::path queue_file = game.user / boss_telemetry::kQueueFile;
    const Consent consent{false, true};
    const auto start = [&] {
        boss_telemetry::Queue queue(queue_file, network.identity.account);
        queue.Load(now, consent);
        return std::make_unique<boss_telemetry::Sender>(
            std::move(queue), [&](const std::vector<net::Json>& events) { return network.Send(events); }, "2.1.0", [&] { return now; }, consent);
    };
    std::unique_ptr<boss_telemetry::Sender> sender = start();
    const auto later = [&] { now += boss_telemetry::kRetryMaxMs + 1; };
    std::vector<std::string> floors;
    const auto expected = [&](int index, std::initializer_list<int> climbed) {
        int64_t total = 0;
        for (const int floor : climbed) total += floor * 100 + index;
        return total;
    };

    // Floor 1: the connection is refused once, the result waits and is delivered at the next try.
    network.refuse = 1;
    ClimbFloor(game, *sender, 1, 4, &floors);
    sender->Step();
    CHECK(sender->pending() == 1 && network.Recorded().empty());
    later();
    sender->Step();
    CHECK(sender->pending() == 0);
    CHECK(network.Recorded() == (std::map<std::string, int64_t>{{ids[2], expected(2, {1})}}));

    // Floor 2 follows at once; the lobby takes it and the answer is lost, so it is sent again and counted once.
    network.lose_answers = 1;
    ClimbFloor(game, *sender, 2, 4, &floors);
    sender->Step();
    CHECK(sender->pending() == 1);
    CHECK(network.Recorded() == (std::map<std::string, int64_t>{{ids[2], expected(2, {1, 2})}}));
    later();
    sender->Step();
    CHECK(sender->pending() == 0);
    CHECK(network.Recorded() == (std::map<std::string, int64_t>{{ids[2], expected(2, {1, 2})}}));

    // A character the lobby has not heard of yet: its floor waits until the characters are synced.
    game.Play([](auto& b) {
        PutCharacter(b, 0, 4, CharacterClass::kWizard, 0xE1, "NEWB");
        PutNative(b, 0, 4, 0x21, 0);
        PutClock(b, 0, 0x21, 5100);
    });
    ids = game.Ids(0);
    CHECK(ids.size() == 5 && game.Shown(0).back() == 0);
    network.skip_characters = true;
    ClimbFloor(game, *sender, 3, 5, &floors);
    later();
    sender->Step();
    CHECK(sender->pending() == 1);
    network.skip_characters = false;
    later();
    sender->Step();
    CHECK(sender->pending() == 0);
    CHECK(network.Recorded() == (std::map<std::string, int64_t>{{ids[2], expected(2, {1, 2, 3})}, {ids[4], expected(4, {3})}}));

    // Floor 4: the same result is published twice and the game closes before the connection is back; the next start sends it.
    network.refuse = 1;
    const net::Json floor4 = ClimbFloor(game, *sender, 4, 5, &floors);
    sender->Publish(floor4);
    sender->Step();
    CHECK(sender->pending() == 1);
    sender.reset();
    sender = start();
    CHECK(sender->pending() == 1);
    later();
    sender->Step();
    CHECK(sender->pending() == 0);
    const int64_t counted_at = *url ? network.Time() : 0;
    const std::map<std::string, int64_t> held{{ids[2], expected(2, {1, 2, 3, 4})}, {ids[4], expected(4, {3, 4})}};
    CHECK(network.Recorded() == held);

    // A floor already counted, sent again, is a duplicate and changes nothing.
    const std::vector<combat::Record> repeat = [&] {
        std::vector<combat::Record> out;
        combat::Record record{ids[2], ClassOfCharacter(game.user, ids[2]), {}};
        for (const combat::Metric metric : combat::kMetrics) combat::At(record.totals, metric) = 1 * 100 + 2;
        out.push_back(record);
        return out;
    }();
    const auto stamped = [&](net::Json event) {
        boss_telemetry::Stamp(event, consent, 1);
        return event;
    };
    const boss_telemetry::Delivery again = network.Send({stamped(combat::BatchOf(repeat, floors[0]))});
    CHECK_DETAIL(again.results.size() == 1 && again.results[0].status == "duplicate",
                 "  floor 1 sent again: expected duplicate; received " + TextOf(again));
    CHECK_DETAIL(network.Recorded() == held, "  totals expected:" + TextOf(held) + "; received:" + TextOf(network.Recorded()));
    // An event without the player's consent to publish is refused before anything else is read.
    const boss_telemetry::Delivery unstamped = network.Send({combat::BatchOf(repeat, floors[0])});
    CHECK_DETAIL(unstamped.results.size() == 1 && unstamped.results[0].status == "rejected" && unstamped.results[0].reason == "batch",
                 "  event without consent: expected rejected/batch; received " + TextOf(unstamped));

    // What the local records hold for the clean characters is what the lobby ranks; the others never reach it.
    std::map<std::string, int64_t> local;
    for (const combat::Record& record : combat::ReadLocalRecords(game.user))
        local[record.id] = combat::At(record.totals, combat::Metric::kTotalDamage).value_or(0);
    CHECK(local.size() == 5 && local[ids[2]] == held.at(ids[2]) && local[ids[4]] == held.at(ids[4]));
    for (const size_t index : {size_t(0), size_t(1), size_t(3)}) {
        CHECK(!network.Recorded().contains(ids[index]));
        combat::Record record{ids[index], ClassOfCharacter(game.user, ids[index]), {}};
        for (const combat::Metric metric : combat::kMetrics) combat::At(record.totals, metric) = 50;
        const boss_telemetry::Delivery refused =
            network.Send({stamped(combat::BatchOf(std::span(&record, 1), AdventureId(0x7f0 + int(index))))});
        CHECK_DETAIL(refused.results.size() == 1 && refused.results[0].status == "rejected" && refused.results[0].reason == "integrity",
                     "  character " + std::to_string(index) + ' ' + ids[index] + TextOf(std::vector<int>{game.Shown(0)[index]}) +
                         ": expected rejected/integrity; received " + TextOf(refused));
    }
    CHECK_DETAIL(network.Recorded() == held, "  totals expected:" + TextOf(held) + "; received:" + TextOf(network.Recorded()));

    if (*url) {
        const net::Json board = network.Board("total_damage", counted_at);
        std::set<std::string> names;
        for (const net::Json& row : board["rows"].items()) names.insert(row["character"].as_string());
        CHECK_DETAIL((names == std::set<std::string>{"ARCH", "NEWB"}), "  expected ARCH and NEWB; received " + board["rows"].dump());
    }
}

// One of four characters has marks of its own; the others only what a build up to 2.1.0 left on everyone its save held.
SlotGame HistoricalGame(const fs::path& folder, const SaveKey& key, uint8_t version, uint32_t proven = kCheat) {
    SlotGame game = SavedGame(folder, -1, key);
    const std::vector<std::string> ids = game.Ids(0);
    CharacterIntegrityStore store(CharacterIntegrityStorePath(game.user));
    store.MarkScope(key, ids[0], proven);
    if (version == 2) {
        store.MarkScope(key, kSharedScope, kCheat | kIntegrityUnresolved);
    } else {
        for (size_t i = 1; i < ids.size(); ++i) store.MarkScope(key, ids[i], kIntegrityUnresolved | kIntegrityUnattributed);
        store.MarkScope(key, kSharedScope, kCheat | kIntegrityUnattributed);
    }
    CHECK(store.Save());
    StampStoreVersion(game.user, version);
    return game;
}

int Recover(const SlotGame& game) { return dcp_character_integrity_recover(game.user.string().c_str()); }

fs::path KeptStore(const SlotGame& game, int version, int copy = 0) {
    return fs::path(CharacterIntegrityStorePath(game.user).string() + ".v" + std::to_string(version) +
                    (copy ? "." + std::to_string(copy) : std::string()) + ".bak");
}

IntegrityUnknown WhyUnknown(const SlotGame& game, const std::string& id) {
    const std::vector<DiscoveredSave> saves = DiscoverSaves(game.user, "");
    CharacterIntegrityReader reader(game.user, saves);
    IntegrityUnknown why = IntegrityUnknown::kNone;
    reader.Character(game.key, id, &why);
    return why;
}

// The stored file against what a migration from version `from` leaves.
std::string StoreText(const SlotGame& game, int from, const std::vector<int>& shown) {
    const fs::path path = CharacterIntegrityStorePath(game.user);
    const std::vector<uint8_t> bytes = fs::is_regular_file(path) ? ReadFile(path) : std::vector<uint8_t>{};
    CharacterIntegrityStore store(path);
    const bool loaded = store.Load();
    std::string text = "  store: version expected 5, received " + (bytes.size() > 4 ? std::to_string(bytes[4]) : std::string("none")) +
                       (loaded ? ", read" : ", unreadable: " + store.error()) + (store.migrated() ? ", migration not written" : ", no migration pending") +
                       "\n    flags of the save: " + std::to_string(store.ScopeFlags(game.key, kSharedScope)) + " (recovered is " +
                       std::to_string(kIntegrityRecovered) + "); of the characters:";
    for (const std::string& id : game.Ids(0)) text += ' ' + id.substr(0, 9) + '=' + std::to_string(store.ScopeFlags(game.key, id));
    text += "\n    copies of version " + std::to_string(from) + ':';
    for (int copy = 0; copy < 8; ++copy)
        if (fs::exists(fs::symlink_status(KeptStore(game, from, copy)))) text += ' ' + KeptStore(game, from, copy).filename().string();
    text += std::string("; last-marks file ") + (fs::exists(store.WitnessPath()) ? "present" : "absent") + "; waiting stage results " +
            std::to_string(combat::ReadWaitingStages(game.user).size()) + '\n';
    return text + Describe(game, 0, game.Ids(0), shown);
}

// LEGACY-INTEGRITY-RECOVERY-E8C4F7, the state DCP-RKN2S3 reported: one character with a proven cheat and three that only
// shared its save.
void TestHistoryIsRecovered(const fs::path& root) {
    for (const char* title : {"CUSA10454", "CUSA07001", "CUSA10209", "CUSA10487"}) {
        for (const int version : {2, 3, 4}) {
            SlotGame game = HistoricalGame(root / (std::string("recovered_") + title + "_v" + std::to_string(version)),
                                           {title, "SAVEDATA00"}, uint8_t(version));
            const fs::path store = CharacterIntegrityStorePath(game.user), ledger = game.user / "character_lineage.json";
            const std::vector<std::string> ids = game.Ids(0);
            const std::vector<uint8_t> historical = ReadFile(store), save = ReadFile(SaveFile(game.user, game.key));
            // The launcher reads the file first, or the game starts first.
            if (version == 2) CHECK(game.Shown(0) == kOneCheaterShown);
            else CHECK(Recover(game) == 1);
            CHECK(ReadFile(store)[4] == 5 && ReadFile(KeptStore(game, version)) == historical);
            AgreeEverywhere(game, kOneCheaterShown, {0});
            const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(game.user);
            CHECK(std::ranges::all_of(snapshot.characters, [](const auto& c) { return c.unknown == IntegrityUnknown::kNone; }));
            CharacterIntegrityStore kept(store);
            CHECK_DETAIL(kept.Load(), StoreText(game, version, kOneCheaterShown));
            CHECK_DETAIL(!kept.migrated(), StoreText(game, version, kOneCheaterShown));
            CHECK_DETAIL(kept.ScopeFlags(game.key, kSharedScope) == (kCheat | kIntegrityUnattributed | kIntegrityRecovered),
                         StoreText(game, version, kOneCheaterShown));
            CHECK_DETAIL(kept.ScopeFlags(game.key, ids[0]) == kCheat, StoreText(game, version, kOneCheaterShown));
            for (size_t i = 1; version > 2 && i < ids.size(); ++i)
                CHECK_DETAIL(kept.ScopeFlags(game.key, ids[i]) == kIntegrityRecovered, StoreText(game, version, kOneCheaterShown));
            CHECK(StoredFlags(game.user, game.key) == kCheat);

            const std::vector<uint8_t> once = ReadFile(store), lineage = ReadFile(ledger);
            CHECK(Recover(game) == 1 && Recover(game) == 1 && game.Shown(0) == kOneCheaterShown);
            CHECK(ReadFile(store) == once && ReadFile(ledger) == lineage && ReadFile(SaveFile(game.user, game.key)) == save);

            game.Play([](auto& b) { CopySlot(b, 0, 1); });
            AgreeEverywhere(game, kOneCheaterShown, {0, 1});
            game.Play([](auto& b) {
                Rename(b, 1, 0, "FAIR");
                Rename(b, 1, 3, "ANNB");
                SlotGame::Progress(b, 1, 3);
            });
            CHECK(game.Ids(1) == ids && game.Shown(0) == kOneCheaterShown && game.Shown(1) == kOneCheaterShown);
            game.Play([](auto& b) { CopySlot(b, 1, 0); });
            CHECK(Recover(game) == 1);
            AgreeEverywhere(game, kOneCheaterShown, {0, 1});
            CHECK(game.Ids(0) == ids && ReadFile(KeptStore(game, version)) == historical);
        }
    }
    SlotGame reported = HistoricalGame(root / "recovered_line", kUsa, 3);
    CHECK(IntegrityLine(reported.user).find("3 clean, 1 cheats, 0 Editor, 0 cheats and Editor, 0 unknown") != std::string::npos);

    // A mark of the whole save, from before marks named characters, with nothing that says whose it was.
    SlotGame wide = SavedGame(root / "recovered_save_wide");
    CharacterIntegrityStore marks(CharacterIntegrityStorePath(wide.user));
    marks.Mark(kUsa, kCheat);
    CHECK(marks.Save() && ReadFile(marks.path())[4] == 1);
    AgreeEverywhere(wide, kFourClean, {0});
    CHECK(StoredFlags(wide.user) == kCheat && ReadFile(marks.path())[4] == 5);
    wide.Cheat(0, 1);
    CHECK(Recover(wide) == 1);
    AgreeEverywhere(wide, {0, int(kCheat), 0, 0}, {0});
}

// What is proven, or recorded by this build, is never recovered.
void TestProofOutlivesRecovery(const fs::path& root) {
    for (const uint32_t proven : {kCheat, kEditor, kCheat | kEditor}) {
        SlotGame game = HistoricalGame(root / ("proof_" + std::to_string(proven)), kUsa, 3, proven);
        CHECK(Recover(game) == 1 && Recover(game) == 1);
        AgreeEverywhere(game, {int(proven), 0, 0, 0}, {0});
    }

    SlotGame game = HistoricalGame(root / "proof_after", kUsa, 3);
    const std::vector<std::string> ids = game.Ids(0);
    CHECK(Recover(game) == 1);
    {
        SaveEdit edit = OpenEdit(game.user);
        CHECK(edit.working().SetLevel(0, 3, 30));
        CHECK(Apply(game.user, edit).ok());
    }
    AgreeEverywhere(game, {int(kCheat), 0, 0, int(kEditor)}, {0});
    game.Play([](auto& b) { CopySlot(b, 0, 1); });
    game.Cheat(1, 2);
    AgreeEverywhere(game, {int(kCheat), 0, int(kCheat), int(kEditor)}, {0, 1});
    CHECK(MarkIntegrityScopes(game.user, kUsa, std::vector<std::string>{ids[1]}, kIntegrityUnresolved | kIntegrityUnattributed) ==
          MarkResult::kMarked);
    CHECK(Recover(game) == 1 && Recover(game) == 1);
    AgreeEverywhere(game, {int(kCheat), -1, int(kCheat), int(kEditor)}, {0, 1});

    // A cheat of a recovered save that cannot be told yet covers the characters played since, for good.
    SlotGame recent = HistoricalGame(root / "proof_recent", kUsa, 3);
    CHECK(Recover(recent) == 1);
    const char* shared[] = {"shared"};
    CHECK(dcp_character_integrity_mark(recent.user.string().c_str(), "CUSA10454", "SAVEDATA00", shared, 1, kCheat | kIntegrityUnresolved) == 1);
    CHECK((recent.Shown(0) == std::vector<int>{int(kCheat), -1, -1, -1}));
    CHECK(WhyUnknown(recent, recent.Ids(0)[1]) == IntegrityUnknown::kAwaitingSave);
    recent.Play([](auto& b) {
        SlotGame::Progress(b, 0, 2);
        PutClock(b, 0, 0x20, 5100);
    });
    CHECK(dcp_character_integrity_settle(recent.user.string().c_str(), "CUSA10454", "SAVEDATA00") == 1);
    CHECK(Recover(recent) == 1 && Recover(recent) == 1);
    AgreeEverywhere(recent, {int(kCheat), 0, -1, 0}, {0});
    CHECK(WhyUnknown(recent, recent.Ids(0)[2]) == IntegrityUnknown::kUnresolvedHistory);

    // In an older file: a cheat still waiting for the save, one of two characters of one game identity, and the marks of
    // a ledger that was lost.
    const std::vector<int> all_but_first{int(kCheat), -1, -1, -1};
    struct Kept {
        const char* name;
        uint8_t version;
        uint32_t shared, second_and_third;
        std::vector<int> expected;
    };
    const Kept kept[] = {
        {"proof_waiting", 4, kCheat | kIntegrityUnresolved | kIntegrityAwaitingSave, kIntegrityUnresolved | kIntegrityUnattributed, all_but_first},
        {"proof_twins", 3, kCheat, kIntegrityUnresolved, {int(kCheat), -1, -1, 0}},
        {"proof_lost_ledger", 3, kIntegrityUnresolved, 0, all_but_first},
    };
    for (const Kept& state : kept) {
        SlotGame older = SavedGame(root / state.name);
        const std::vector<std::string> named = older.Ids(0);
        CharacterIntegrityStore store(CharacterIntegrityStorePath(older.user));
        store.MarkScope(kUsa, named[0], kCheat);
        store.MarkScope(kUsa, kSharedScope, state.shared);
        for (const size_t i : {size_t(1), size_t(2)}) store.MarkScope(kUsa, named[i], state.second_and_third);
        CHECK(store.Save());
        StampStoreVersion(older.user, state.version);
        for (int start = 0; start < 2; ++start) {
            CHECK(Recover(older) == 1);
            CHECK_DETAIL(older.Shown(0) == state.expected, Describe(older, 0, named, state.expected));
        }
    }

    // The ledger is gone when the older file is read: its proven mark may be anyone's, so nobody is recovered.
    for (const bool game_first : {false, true}) {
        SlotGame lost = HistoricalGame(root / (game_first ? "proof_no_ledger_game" : "proof_no_ledger"), kUsa, 3);
        CHECK(fs::remove(lost.user / "character_lineage.json"));
        if (game_first) CHECK(Recover(lost) == 1);
        for (int read = 0; read < 2; ++read) CHECK(lost.Shown(0) == std::vector<int>(4, -1));
        CHECK(Recover(lost) == 1 && lost.Shown(0) == std::vector<int>(4, -1));
    }
}

void TestUnreadableStoresAreNotRecovered(const fs::path& root) {
    SlotGame game = HistoricalGame(root / "unreadable", kUsa, 3);
    const fs::path store = CharacterIntegrityStorePath(game.user);
    const std::vector<uint8_t> historical = ReadFile(store);
    const std::string second = game.Ids(0)[1];
    std::vector<uint8_t> future = historical;
    future[4] = 6;
    const std::pair<std::vector<uint8_t>, IntegrityUnknown> files[] = {
        {std::vector<uint8_t>(historical.begin(), historical.end() - 1), IntegrityUnknown::kStoreUnreadable},
        {future, IntegrityUnknown::kNewerVersion},
    };
    for (const auto& [bytes, why] : files) {
        WriteFile(store, bytes);
        CHECK(Recover(game) == 0 && game.Shown(0) == std::vector<int>(4, -1) && WhyUnknown(game, second) == why);
        CHECK(ReadFile(store) == bytes && !fs::exists(KeptStore(game, 3)) && !fs::exists(KeptStore(game, 6)));
    }

    // A path that is there and cannot be read, also for an administrator.
    fs::remove(store);
#ifdef _WIN32
    fs::create_directory(store);
#else
    fs::create_symlink(store.filename(), store);
#endif
    CHECK(game.Shown(0) == std::vector<int>(4, -1) && WhyUnknown(game, second) == IntegrityUnknown::kReadFailure);
    fs::remove(store);
    WriteFile(store, historical);
    CHECK(WhyUnknown(game, second) == IntegrityUnknown::kNone && game.Shown(0) == kOneCheaterShown);

    const IntegrityUnknown reasons[] = {IntegrityUnknown::kUnresolvedHistory, IntegrityUnknown::kNoIdentity,
                                        IntegrityUnknown::kStoreUnreadable, IntegrityUnknown::kReadFailure,
                                        IntegrityUnknown::kNewerVersion, IntegrityUnknown::kAmbiguousCheat, IntegrityUnknown::kNone};
    CHECK(IntegrityUnknownHelps(reasons).size() == 5);
    const std::string facts = SessionFacts("[run] 2026-12-19T10:00:00\n"
                                           "Character integrity: store version 5: 1 proven, 3 recovered, 0 undetermined, 0 waiting\n"
                                           "Leaderboards: character integrity: 3 clean, 1 cheats\n"
                                           "Combat Statistics: character 01234567 not identified (not in the saved file yet)\n"
                                           "Combat Statistics: snapshot 4\n");
    CHECK(facts.find("3 recovered") != std::string::npos && facts.find("3 clean") != std::string::npos);
    CHECK(facts.find("not identified") != std::string::npos && facts.find("snapshot") == std::string::npos);
}

void TestInterruptedRecovery(const fs::path& root) {
    // The store is held by another process: the recovery is read, and written by the next caller.
    SlotGame busy = HistoricalGame(root / "recovery_busy", kUsa, 3);
    const fs::path store = CharacterIntegrityStorePath(busy.user);
    const std::vector<uint8_t> historical = ReadFile(store);
    std::vector<int> while_busy;
    CHECK(WithCharacterFileLock(store, [&] {
        while_busy = busy.Shown(0);
        return true;
    }));
    CHECK(while_busy == kOneCheaterShown && ReadFile(store) == historical && !fs::exists(KeptStore(busy, 3)));
    CHECK(Recover(busy) == 1 && ReadFile(store)[4] == 5 && ReadFile(KeptStore(busy, 3)) == historical);

    // The process died with the old file copied and the new one half written.
    SlotGame died = HistoricalGame(root / "recovery_died", kUsa, 3);
    const fs::path file = CharacterIntegrityStorePath(died.user);
    const std::vector<uint8_t> before = ReadFile(file);
    WriteFile(KeptStore(died, 3), before);
    WriteFile(fs::path(file.string() + ".tmp1"), std::vector<uint8_t>(before.begin(), before.begin() + 9));
    CHECK(Recover(died) == 1 && ReadFile(KeptStore(died, 3)) == before);
    AgreeEverywhere(died, kOneCheaterShown, {0});

    // Other processes mark characters while the file is recovered; each tries again when it finds the file in use.
    SlotGame raced = HistoricalGame(root / "recovery_raced", kUsa, 3);
    const std::vector<std::string> ids = raced.Ids(0);
    std::array<bool, 3> done{};
    const auto insist = [&](size_t writer, const std::function<bool()>& work) {
        for (int attempt = 0; attempt < 20 && !done[writer]; ++attempt) done[writer] = work();
    };
    const auto mark = [&](size_t index, uint32_t bits) {
        return MarkIntegrityScopes(raced.user, kUsa, std::vector<std::string>{ids[index]}, bits) != MarkResult::kFailed;
    };
    std::vector<std::thread> writers;
    writers.emplace_back([&] { insist(0, [&] { return Recover(raced) == 1; }); });
    writers.emplace_back([&] { insist(1, [&] { return mark(1, kCheat); }); });
    writers.emplace_back([&] { insist(2, [&] { return mark(2, kEditor); }); });
    for (std::thread& writer : writers) writer.join();
    CHECK(done[0] && done[1] && done[2]);
    AgreeEverywhere(raced, {int(kCheat), int(kCheat), int(kEditor), 0}, {0});

    // An older save imported, then the backup restored.
    SlotGame game = HistoricalGame(root / "recovery_import", kUsa, 3);
    const std::vector<std::string> same = game.Ids(0);
    const std::vector<uint8_t> older = ReadFile(SaveFile(game.user, kUsa));
    game.Play([](auto& b) { for (int i = 0; i < 4; ++i) SlotGame::Progress(b, 0, i); });
    CHECK(Recover(game) == 1);
    const std::vector<uint8_t> backup = ReadFile(SaveFile(game.user, kUsa));
    for (const bool restored : {false, true}) {
        const std::vector<uint8_t>& bytes = restored ? backup : older;
        {
            const SaveEdit open = OpenEdit(game.user);
            CHECK(character_sync::PrepareReplacement(game.user, open.save(), bytes, restored));
        }
        WriteFile(SaveFile(game.user, kUsa), bytes);
        CHECK(game.Ids(0) == same);
        AgreeEverywhere(game, kOneCheaterShown, {0});
    }
}

// LEGACY-INTEGRITY-RECOVERY-E8C4F7: a recovered character the lobby knew as unknown ranks what it does from now on, and
// the Amazon of DCP-Z3MK7H, whose round 17 ended before any save named it, is credited once its save does.
void TestRecoveredResultsRank(const fs::path& root, const char* url) {
    using boss_telemetry::Consent;
    SlotGame game = HistoricalGame(root / (*url ? "recovery_worker" : "recovery_model"), kUsa, 3);
    const std::vector<std::string> ids = game.Ids(0);
    TowerNetwork network;
    network.url = url;
    network.user = game.user;
    network.identity = net::load_identity(game.user);
    CHECK(network.identity.ok());
    const Consent consent{false, true};
    const auto send = [&](const std::string& id, int64_t amount, int adventure) -> std::string {
        combat::Record record{id, ClassOfCharacter(game.user, id), {}};
        for (const combat::Metric metric : combat::kMetrics) combat::At(record.totals, metric) = amount;
        net::Json event = combat::BatchOf(std::span(&record, 1), AdventureId(adventure));
        boss_telemetry::Stamp(event, consent, 1);
        const boss_telemetry::Delivery answer = network.Send(std::vector<net::Json>{event});
        if (answer.results.size() != 1) return TextOf(answer);
        const auto& result = answer.results[0];
        return result.reason.empty() ? result.status : result.status + '/' + result.reason;
    };

    network.reported_as = [](character_sync::Snapshot& snapshot) {
        for (character_sync::Character& c : snapshot.characters)
            if (c.integrity == 0) c.integrity = -1;
    };
    CHECK(send(ids[3], 50, 0x900) == "rejected/integrity" && send(ids[0], 50, 0x901) == "rejected/integrity");
    network.reported_as = nullptr;
    CHECK(ReadFile(CharacterIntegrityStorePath(game.user))[4] == 5);
    CHECK(send(ids[3], 60, 0x902) == "accepted" && send(ids[3], 60, 0x902) == "duplicate");
    CHECK((network.Recorded() == std::map<std::string, int64_t>{{ids[3], 60}}));

    const std::string account = network.Account();
    const uint64_t now = 100000;
    std::string native;
    const auto start = [&] {
        boss_telemetry::Queue queue(game.user / boss_telemetry::kQueueFile, network.identity.account);
        queue.Load(now, consent);
        auto sender = std::make_unique<boss_telemetry::Sender>(
            std::move(queue), [&](const std::vector<net::Json>& events) { return network.Send(events); }, "2.1.0", [&] { return now; }, consent);
        sender->SetStageHold([&](const BossBattleTelemetryStage& stage) {
            return stage.save_integrity < 0 &&
                   combat::KeepWaitingStage(game.user, {account, game.key.title_id, game.key.save_dir, native,
                                                        character_sync::LiveCampaign().value(), stage, 0});
        });
        return sender;
    };
    std::unique_ptr<boss_telemetry::Sender> sender = start();

    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "AMZN", 0);
    live.Play({4});
    native = live.Native(4);
    CHECK(combat::OwnerOfTotals("", game.Identify(native)) == combat::TotalsOwner::kWaiting && game.Runtime(native) == -1);
    CHECK(combat::OwnerOfTotals(ids[1], {ids[1], false}) == combat::TotalsOwner::kNamed &&
          combat::OwnerOfTotals(ids[1], {ids[2], false}) == combat::TotalsOwner::kConflicting);

    const auto stage_of = [](int number, int integrity) {
        BossBattleTelemetryStage stage{};
        std::snprintf(stage.id, sizeof(stage.id), "%s", AdventureId(number).c_str());
        stage.round = 17;
        stage.outcome = BOSS_BATTLE_STAGE_CLEAR;
        stage.class_index = int(CharacterClass::kAmazon);
        stage.level = 99;
        stage.mode = BOSS_BATTLE_TELEMETRY_MODE_SOLO;
        stage.save_integrity = integrity;
        stage.ineligible = boss_battle_telemetry_ineligible(integrity, 0, 0, 1);
        return stage;
    };
    const std::map<combat::Metric, int64_t> reported{{combat::Metric::kTotalDamage, 3700683},
                                                     {combat::Metric::kHighestHit, 11235},
                                                     {combat::Metric::kEnemiesDefeated, 68},
                                                     {combat::Metric::kCriticalHits, 140},
                                                     {combat::Metric::kDamageTaken, 1555}};
    combat::WaitingTotals totals;
    totals.adventure = AdventureId(0x910);
    totals.title_id = game.key.title_id;
    totals.save_dir = game.key.save_dir;
    totals.native = native;
    totals.klass = int(CharacterClass::kAmazon);
    for (const auto& [metric, amount] : reported) combat::At(totals.totals, metric) = amount;
    totals.eligible = true;
    totals.campaign = character_sync::LiveCampaign().value();
    CHECK(combat::KeepWaitingTotals(game.user, totals));
    sender->StageFinished(stage_of(0x911, -1));
    sender->Step();
    CHECK(sender->pending() == 0 && combat::ReadWaitingStages(game.user).size() == 1 && network.StagesCleared() == 0);
    CHECK(combat::ResolveWaitingStages(game.user, account, false).empty() && combat::ResolveWaitingTotals(game.user, false).empty());

    live.Save(0);
    sender.reset();
    live.Restart();
    sender = start();
    CHECK((game.Shown(0) == std::vector<int>{int(kCheat), 0, 0, 0, 0}));
    const std::string amazon = game.Ids(0).back();
    int64_t counted_at = 0;
    // Handed over twice, as after a crash before the kept results were removed.
    for (int turn = 0; turn < 2; ++turn) {
        const std::vector<combat::ResolvedTotals> saved = combat::ResolveWaitingTotals(game.user, true);
        const combat::ResolvedStages stages = combat::ResolveWaitingStages(game.user, account, true);
        CHECK(saved.size() == 1 && saved[0].eligible && saved[0].record.id == amazon);
        CHECK(stages.unnamed.empty() && stages.named.size() == 1 && stages.named[0].save_integrity == 0 && stages.named[0].round == 17);
        for (const combat::ResolvedTotals& entry : saved) sender->Publish(combat::BatchOf(std::span(&entry.record, 1), entry.adventure));
        for (const BossBattleTelemetryStage& stage : stages.named) sender->PublishStage(stage);
        sender->Step();
        if (*url && !turn) counted_at = network.Time();
        CHECK_DETAIL(sender->pending() == 0, "  events still queued: " + std::to_string(sender->pending()));
        const int64_t cleared = network.StagesCleared();
        CHECK_DETAIL(cleared == 1, "  Stages Cleared expected 1, received " + std::to_string(cleared));
        const std::map<std::string, int64_t> counted{{ids[3], 60}, {amazon, 3700683}}, recorded = network.Recorded();
        CHECK_DETAIL(recorded == counted, "  totals expected:" + TextOf(counted) + "; received:" + TextOf(recorded));
        if (turn) CHECK(combat::ForgetWaitingTotals(game.user, saved) && combat::ForgetWaitingStages(game.user, stages));
    }
    CHECK(combat::ReadWaitingStages(game.user).empty() && combat::ReadWaitingTotals(game.user).empty());
    const std::vector<combat::Record> local = combat::ReadLocalRecords(game.user);
    const auto mine = std::ranges::find(local, amazon, &combat::Record::id);
    CHECK(mine != local.end());
    if (mine != local.end())
        for (const auto& [metric, amount] : reported) CHECK(combat::At(mine->totals, metric) == amount);

    // Without a character that can be told, or with one that has marks, a clear is not credited.
    for (const int integrity : {-1, int(kCheat), int(kEditor)}) sender->PublishStage(stage_of(0x920 + integrity, integrity));
    sender->Step();
    CHECK(sender->pending() == 0 && network.StagesCleared() == 1);

    // A lost local file is read from the last marks. Without them too the first character reads clean, and what the lobby
    // was told before stays.
    fs::remove(CharacterIntegrityStorePath(game.user));
    CHECK(game.Shown(0)[0] == int(kCheat));
    fs::remove(CharacterIntegrityStorePath(game.user));
    fs::remove(CharacterIntegrityStore(CharacterIntegrityStorePath(game.user)).WitnessPath());
    CHECK(game.Shown(0)[0] == 0 && send(ids[0], 70, 0x903) == "rejected/integrity" && !network.Recorded().contains(ids[0]));

    if (!*url) return;
    for (const auto& [metric, amount] : reported) {
        const char* wire = combat::MetricWire(metric);
        std::map<std::string, std::string> rows;
        const net::Json ranking = network.Board(wire, counted_at);
        for (const net::Json& row : ranking["rows"].items())
            if (row["me"].as_bool()) rows[row["character"].as_string()] = row[wire].as_string();
        CHECK_DETAIL((rows == std::map<std::string, std::string>{{"AMZN", std::to_string(amount)}, {"ANNA", "60"}}),
                     std::string("  board ") + wire + ": expected AMZN=" + std::to_string(amount) + " ANNA=60; received " + ranking["rows"].dump());
    }
    const net::Json cleared = network.Board("stages_cleared", counted_at);
    CHECK_DETAIL(std::ranges::any_of(cleared["rows"].items(), [](const net::Json& row) { return row["me"].as_bool() && row["count"].as_int() == 1; }),
                 "  board stages_cleared: expected this player with 1; received " + cleared["rows"].dump() + "; " + AdventureId(0x911));
}

// LEGACY-INTEGRITY-MIGRATION-SAFETY-C9F3A7: the migration is safe to interrupt, repeat and undo by hand.
fs::path WitnessOf(const SlotGame& game) { return CharacterIntegrityStore(CharacterIntegrityStorePath(game.user)).WitnessPath(); }

void MarkCharacter(const SlotGame& game, int index, uint32_t bits) {
    const std::string native = game.Native(0, index);
    const char* names[] = {native.c_str()};
    CHECK(dcp_character_integrity_mark(game.user.string().c_str(), game.key.title_id.c_str(), game.key.save_dir.c_str(), names, 1, bits) == 1);
}

// A path that is there and cannot be read, also for an administrator.
void MakeUnreadable(const fs::path& path) {
#ifdef _WIN32
    fs::create_directory(path);
#else
    fs::create_symlink(path.filename(), path);
#endif
}

void TestEveryMigratedVersionIsKept(const fs::path& root) {
    for (const int version : {2, 3, 4}) {
        SlotGame game = HistoricalGame(root / ("kept_v" + std::to_string(version)), kUsa, uint8_t(version));
        const fs::path store = CharacterIntegrityStorePath(game.user);
        const std::vector<uint8_t> historical = ReadFile(store);
        CHECK(Recover(game) == 1);
        const std::vector<uint8_t> migrated = ReadFile(store);
        CHECK(migrated[4] == 5 && ReadFile(KeptStore(game, version)) == historical && fs::exists(WitnessOf(game)));
        CHECK(Recover(game) == 1 && ReadFile(store) == migrated && ReadFile(KeptStore(game, version)) == historical);
        CHECK(!fs::exists(KeptStore(game, version, 1)) && game.Shown(0) == kOneCheaterShown);
    }

    // Version 1 held one save-wide mark; it is migrated and kept like the others.
    SlotGame legacy = SavedGame(root / "kept_v1");
    const fs::path store = CharacterIntegrityStorePath(legacy.user);
    fs::remove(store);
    fs::remove(WitnessOf(legacy));
    CharacterIntegrityStore first(store);
    CHECK(first.Load());
    first.Mark(kUsa, kCheat);
    CHECK(first.Save());
    fs::remove(first.WitnessPath());
    const std::vector<uint8_t> original = ReadFile(store);
    CHECK(original[4] == 1);
    CHECK(Recover(legacy) == 1);
    const std::vector<uint8_t> migrated = ReadFile(store);
    CHECK_DETAIL(migrated[4] == 5, StoreText(legacy, 1, kFourClean));
    CHECK_DETAIL(fs::exists(KeptStore(legacy, 1)) && ReadFile(KeptStore(legacy, 1)) == original, StoreText(legacy, 1, kFourClean));
    CHECK_DETAIL(fs::exists(WitnessOf(legacy)) && ReadFile(WitnessOf(legacy)) == migrated, StoreText(legacy, 1, kFourClean));
    CHECK_DETAIL(legacy.Shown(0) == kFourClean, StoreText(legacy, 1, kFourClean));
    CHECK_DETAIL(StoredFlags(legacy.user) == kCheat, StoreText(legacy, 1, kFourClean));
    CHECK(Recover(legacy) == 1 && ReadFile(store) == migrated && !fs::exists(KeptStore(legacy, 1, 1)));
}

BossBattleTelemetryStage HeldStage(int number, unsigned flags = 0) {
    BossBattleTelemetryStage stage{};
    std::snprintf(stage.id, sizeof(stage.id), "%s", AdventureId(number).c_str());
    stage.round = 17;
    stage.outcome = BOSS_BATTLE_STAGE_CLEAR;
    stage.class_index = int(CharacterClass::kAmazon);
    stage.level = 99;
    stage.mode = BOSS_BATTLE_TELEMETRY_MODE_SOLO;
    stage.save_integrity = -1;
    stage.attempt_flags = flags;
    stage.ineligible = boss_battle_telemetry_ineligible(-1, flags, 0, 1);
    return stage;
}

void TestBackupsAreNeverReplaced(const fs::path& root) {
    SlotGame game = HistoricalGame(root / "backup_names", kUsa, 3);
    const fs::path store = CharacterIntegrityStorePath(game.user);
    const std::vector<uint8_t> historical = ReadFile(store);
    const std::vector<uint8_t> earlier{'D', 'C', 'P', 'I', 1, 0, 0, 0, 0, 0, 0, 0};
    WriteFile(KeptStore(game, 3), earlier);
    CHECK(Recover(game) == 1);
    CHECK(ReadFile(KeptStore(game, 3)) == earlier && ReadFile(KeptStore(game, 3, 1)) == historical && ReadFile(store)[4] == 5);
    CHECK(Recover(game) == 1 && !fs::exists(KeptStore(game, 3, 2)));

    // Without a copy the file is not replaced. No new mark can be written either, so nobody reads clean until it can.
    const std::vector<int> unknown(4, -1);
    SlotGame blocked = HistoricalGame(root / "backup_blocked", kUsa, 3);
    const fs::path file = CharacterIntegrityStorePath(blocked.user);
    const std::vector<uint8_t> kept = ReadFile(file);
    for (int copy = 0; copy < 8; ++copy) MakeUnreadable(KeptStore(blocked, 3, copy));
    {
        CharacterIntegrityStore failing(file);
        CHECK(failing.Load() && failing.migrated() && !failing.Save() && !failing.error().empty());
        CHECK(ReadFile(file) == kept && !fs::exists(failing.WitnessPath()));
    }
    const std::string second = blocked.Ids(0)[1], native = blocked.Native(0, 1);
    const char* names[] = {native.c_str()};
    for (int attempt = 0; attempt < 2; ++attempt) {
        CHECK_DETAIL(blocked.Shown(0) == unknown, StoreText(blocked, 3, unknown));
        CHECK_DETAIL(WhyUnknown(blocked, second) == IntegrityUnknown::kWriteFailure, IntegrityUnknownText(WhyUnknown(blocked, second)));
        CHECK_DETAIL(Recover(blocked) == 0, StoreText(blocked, 3, unknown));
        CHECK(dcp_character_integrity_mark(blocked.user.string().c_str(), "CUSA10454", "SAVEDATA00", names, 1, kCheat) == 0);
        CHECK_DETAIL(ReadFile(file) == kept && !fs::exists(WitnessOf(blocked)), StoreText(blocked, 3, unknown));
    }
    for (int copy = 0; copy < 8; ++copy) fs::remove(KeptStore(blocked, 3, copy));
    CHECK_DETAIL(Recover(blocked) == 1 && ReadFile(file)[4] == 5, StoreText(blocked, 3, kOneCheaterShown));
    CHECK_DETAIL(ReadFile(KeptStore(blocked, 3)) == kept, StoreText(blocked, 3, kOneCheaterShown));
    CHECK_DETAIL(blocked.Shown(0) == kOneCheaterShown, StoreText(blocked, 3, kOneCheaterShown));
}

// A stage result whose character cannot be read while the storage fails is kept, not sent as unranked.
void TestStorageFailureKeepsWaitingResults(const fs::path& root) {
    SlotGame game = HistoricalGame(root / "storage_failure", kUsa, 3);
    const fs::path store = CharacterIntegrityStorePath(game.user);
    const std::vector<uint8_t> historical = ReadFile(store);
    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "AMZN", 0);
    live.Play({4});
    CHECK(combat::KeepWaitingStage(game.user, {"1001", game.key.title_id, game.key.save_dir, live.Native(4),
                                               character_sync::LiveCampaign().value(), HeldStage(0x1701), 0}));
    live.KeepTotals(4, 900, "00000000000000000000000000001702");
    live.Save(0);
    live.Restart();

    WriteFile(store, historical);
    fs::remove(WitnessOf(game));
    fs::remove(KeptStore(game, 3));
    for (int copy = 0; copy < 8; ++copy) MakeUnreadable(KeptStore(game, 3, copy));
    for (int attempt = 0; attempt < 2; ++attempt) {
        CHECK(combat::ResolveWaitingStages(game.user, "1001", true).empty() && combat::ResolveWaitingTotals(game.user, true).empty());
        CHECK_DETAIL(combat::ReadWaitingStages(game.user).size() == 1, StoreText(game, 3, std::vector<int>(5, -1)));
    }
    for (int copy = 0; copy < 8; ++copy) fs::remove(KeptStore(game, 3, copy));
    const combat::ResolvedStages stages = combat::ResolveWaitingStages(game.user, "1001", true);
    CHECK_DETAIL(stages.unnamed.empty() && stages.named.size() == 1 && stages.named[0].save_integrity == 0,
                 StoreText(game, 3, {int(kCheat), 0, 0, 0, 0}));
    const std::vector<combat::ResolvedTotals> totals = combat::ResolveWaitingTotals(game.user, true);
    CHECK(totals.size() == 1 && totals[0].eligible && ReadFile(store)[4] == 5 && ReadFile(KeptStore(game, 3)) == historical);
}

void TestInterruptedMigrationCompletes(const fs::path& root) {
    SlotGame game = HistoricalGame(root / "interrupted_migration", kUsa, 4);
    const fs::path store = CharacterIntegrityStorePath(game.user), witness = WitnessOf(game);
    const std::vector<uint8_t> historical = ReadFile(store);
    CHECK(Recover(game) == 1);
    const std::vector<uint8_t> migrated = ReadFile(store), last = ReadFile(witness);
    CHECK(last == migrated && ReadFile(KeptStore(game, 4)) == historical);

    // The process died after the copy and the last-marks file but before the new file; and before the last-marks file.
    for (const bool witness_written : {true, false}) {
        WriteFile(store, historical);
        fs::remove(witness);
        if (witness_written) WriteFile(witness, last);
        WriteFile(fs::path(store.string() + ".tmp77"), std::vector<uint8_t>(migrated.begin(), migrated.begin() + 9));
        CHECK(game.Shown(0) == kOneCheaterShown);
        CHECK(Recover(game) == 1 && ReadFile(store) == migrated && ReadFile(witness) == last);
        CHECK(ReadFile(KeptStore(game, 4)) == historical && !fs::exists(KeptStore(game, 4, 1)));
        fs::remove(fs::path(store.string() + ".tmp77"));
    }
}

void TestRestoredFileDoesNotRecoverAgain(const fs::path& root) {
    for (const int version : {2, 3, 4}) {
        for (const uint32_t bits : {kCheat, kEditor}) {
            SlotGame game = HistoricalGame(root / ("restored_v" + std::to_string(version) + (bits == kCheat ? "c" : "e")), kUsa,
                                           uint8_t(version));
            const fs::path store = CharacterIntegrityStorePath(game.user);
            const std::vector<uint8_t> historical = ReadFile(store);
            CHECK(Recover(game) == 1 && game.Shown(0) == kOneCheaterShown);
            MarkCharacter(game, 2, bits);
            const std::vector<int> now{int(kCheat), 0, int(bits), 0};
            const std::vector<uint8_t> current = ReadFile(store);
            CHECK(game.Shown(0) == now);
            // A restore, a manual copy of a backup, or the copy this migration kept.
            for (int round = 0; round < 2; ++round) {
                WriteFile(store, round ? ReadFile(KeptStore(game, version)) : historical);
                CHECK(game.Shown(0) == now);
                CHECK(Recover(game) == 1 && game.Shown(0) == now && ReadFile(store) == current);
                CHECK(StoredFlags(game.user, game.key) == (kCheat | bits) && ReadFile(KeptStore(game, version)) == historical);
            }
            AgreeEverywhere(game, {int(kCheat), 0, int(bits), 0}, {0});
        }
    }

    // A later ambiguous cheat, the old save imported, and the old file put back: the character stays unknown.
    SlotGame game = HistoricalGame(root / "restored_ambiguous", kUsa, 3);
    const fs::path store = CharacterIntegrityStorePath(game.user), witness = WitnessOf(game);
    const std::vector<uint8_t> historical = ReadFile(store), older = ReadFile(SaveFile(game.user, kUsa));
    CHECK(Recover(game) == 1);
    const std::vector<std::string> ids = game.Ids(0);
    {
        CharacterIntegrityStore later(store);
        CHECK(later.Load());
        later.MarkScope(kUsa, ids[2], kIntegrityUnresolved | kIntegrityUnattributed);
        CHECK(later.Save());
    }
    const std::vector<int> unknown{int(kCheat), 0, -1, 0};
    CHECK(game.Shown(0) == unknown);
    game.Play([](auto& b) { for (int i = 0; i < 4; ++i) SlotGame::Progress(b, 0, i); });
    CHECK(Recover(game) == 1);
    {
        const SaveEdit open = OpenEdit(game.user);
        CHECK(character_sync::PrepareReplacement(game.user, open.save(), older, false));
    }
    WriteFile(SaveFile(game.user, kUsa), older);
    WriteFile(store, historical);
    CHECK(game.Ids(0) == ids && game.Shown(0) == unknown);
    CHECK(Recover(game) == 1 && game.Shown(0) == unknown);

    // Nothing local remembers it once the last-marks file is gone too; the lobby still does.
    const std::vector<uint8_t> witnessed = ReadFile(witness);
    fs::remove(witness);
    WriteFile(store, historical);
    CHECK(game.Shown(0) == kOneCheaterShown);
    WriteFile(witness, std::vector<uint8_t>{'j', 'u', 'n', 'k'});
    WriteFile(store, historical);
    CHECK(game.Shown(0) == kOneCheaterShown && Recover(game) == 1 && ReadFile(witness)[4] == 5);

    // An unreadable last-marks file reads as unknown for everyone, and nothing is written.
    WriteFile(store, historical);
    fs::remove(witness);
    MakeUnreadable(witness);
    CHECK(game.Shown(0) == std::vector<int>(4, -1) && WhyUnknown(game, ids[1]) == IntegrityUnknown::kReadFailure);
    Recover(game);
    CHECK(ReadFile(store) == historical);
    fs::remove(witness);
    WriteFile(witness, witnessed);
    CHECK(Recover(game) == 1 && game.Shown(0) == unknown);

    // A file of a version this build does not know is never read, merged or replaced.
    const std::vector<uint8_t> current = ReadFile(store), last = ReadFile(witness);
    std::vector<uint8_t> future = current;
    future[4] = 6;
    WriteFile(store, future);
    CHECK(Recover(game) == 0 && ReadFile(store) == future && ReadFile(witness) == last);
    CHECK(WhyUnknown(game, ids[1]) == IntegrityUnknown::kNewerVersion);

    // A build that predates version 5 reads a migrated file as unreadable, so it cannot reuse it: the history bit is not
    // a version 4 mark.
    std::vector<uint8_t> as_older = current;
    as_older[4] = 4;
    CharacterIntegrityStore old_reader(store);
    CHECK(!old_reader.Parse(as_older) && old_reader.problem() == IntegrityUnknown::kStoreUnreadable);
}

// A file of this version put back, a lost file and a write that fails: the last marks and the file stay in step.
void TestLastMarksOutliveTheFile(const fs::path& root) {
    SlotGame game = HistoricalGame(root / "last_marks", kUsa, 3);
    const fs::path store = CharacterIntegrityStorePath(game.user), witness = WitnessOf(game);
    CHECK(Recover(game) == 1);
    const std::vector<uint8_t> recovered = ReadFile(store);
    CHECK(recovered[4] == 5);
    MarkCharacter(game, 2, kCheat);
    MarkCharacter(game, 3, kEditor);
    const std::vector<int> now{int(kCheat), 0, int(kCheat), int(kEditor)}, unknown(4, -1);
    const std::vector<uint8_t> current = ReadFile(store);
    const std::string second = game.Ids(0)[1];
    CHECK(current != recovered && ReadFile(witness) == current && game.Shown(0) == now);
    for (const bool lost : {false, true}) {
        for (const bool game_first : {false, true}) {
            if (lost) fs::remove(store);
            else WriteFile(store, recovered);
            if (game_first) CHECK(Recover(game) == 1);
            AgreeEverywhere(game, now, {0});
            CHECK(Recover(game) == 1 && ReadFile(store) == current && ReadFile(witness) == current);
        }
    }
    CHECK(!fs::exists(KeptStore(game, 5)));

    // Damage is never read as clean, whichever of the two files is left.
    const std::vector<uint8_t> junk{'j', 'u', 'n', 'k'};
    WriteFile(store, junk);
    CHECK(game.Shown(0) == unknown && Recover(game) == 0 && ReadFile(store) == junk && ReadFile(witness) == current);
    fs::remove(store);
    WriteFile(witness, junk);
    CHECK(game.Shown(0) == unknown && WhyUnknown(game, second) == IntegrityUnknown::kStoreUnreadable);
    CHECK(Recover(game) == 0 && !fs::exists(store) && ReadFile(witness) == junk);
    std::vector<uint8_t> future = current;
    future[4] = 6;
    WriteFile(store, current);
    WriteFile(witness, future);
    CHECK(WhyUnknown(game, second) == IntegrityUnknown::kNewerVersion);
    CHECK(Recover(game) == 0 && ReadFile(store) == current && ReadFile(witness) == future);
    WriteFile(witness, current);
    CHECK(game.Shown(0) == now);

    // A mark whose file could not be replaced leaves no trace in the last marks.
    for (const bool had_witness : {true, false}) {
        CharacterIntegrityStore failing(store);
        CHECK(failing.Load());
        failing.MarkScope(kUsa, second, kEditor);
        if (!had_witness) fs::remove(witness);
        fs::remove(store);
        fs::create_directory(store);
        CHECK(!failing.Save() && !failing.error().empty());
        CHECK(had_witness ? ReadFile(witness) == current : !fs::exists(witness));
        fs::remove(store);
        WriteFile(store, current);
        CHECK(game.Shown(0) == now);
    }

    // Ambiguous cheats that come and go move the file between versions 2 and 5 without using up the backup names.
    SlotGame busy = SavedGame(root / "last_marks_names");
    busy.Cheat(0, 0);
    const fs::path file = CharacterIntegrityStorePath(busy.user);
    for (int turn = 10; turn < 30; ++turn) {
        const SaveKey other{"CUSA10454", "SAVEDATA" + std::to_string(turn)};
        for (const bool waiting : {true, false}) {
            CharacterIntegrityStore marks(file);
            CHECK(marks.Load() && marks.version() == (waiting ? 2u : 5u));
            if (waiting) marks.MarkScope(other, kSharedScope, kCheat | kIntegrityUnresolved | kIntegrityAwaitingSave);
            else marks.UnmarkScope(other, kSharedScope, kIntegrityUnresolved | kIntegrityAwaitingSave);
            CHECK(marks.Save());
        }
    }
    CHECK(fs::exists(KeptStore(busy, 2)) && !fs::exists(KeptStore(busy, 2, 1)));
    CHECK(busy.Shown(0) == kOneCheaterShown);
}

// RELEASE-2.2.0-FINAL-CLOSURE-F8D3C6: the cheats of a campaign that was never saved are in online_integrity_pending.json
// alone. One that cannot be read here is never replaced, and nobody reads as clean beside it; a damaged one is kept aside.
void TestWaitingCheatsAreSafe(const fs::path& root) {
    SlotGame game = SavedGame(root / "waiting_cheats");
    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "HELD", 0);
    live.Play({4});
    live.Cheat(4);
    const fs::path file = PendingIntegrityPath(game.user), store = CharacterIntegrityStorePath(game.user);
    const std::vector<uint8_t> held = ReadFile(file), marks = ReadFile(store);
    const std::string first = game.Ids(0)[0], user = game.user.string(), future = R"({"version":2,"saves":{}})";
    CHECK(live.Waits() && game.Shown(0) == kFourClean);
    const auto refused = [&](IntegrityUnknown why) {
        CHECK(live.Mark(live.Native(4), kCheat) == 0 && Recover(game) == 0);
        CHECK(dcp_character_integrity_settle(user.c_str(), "CUSA10454", "SAVEDATA00") == 0 && ReadFile(store) == marks);
        CHECK_DETAIL(game.Shown(0) == std::vector<int>(4, -1) && WhyUnknown(game, first) == why, IntegrityUnknownText(WhyUnknown(game, first)));
    };
    const std::vector<uint8_t> newer(future.begin(), future.end());
    WriteFile(file, newer);
    refused(IntegrityUnknown::kNewerVersion);
    CHECK(ReadFile(file) == newer && fs::remove(file));
    MakeUnreadable(file);
    refused(IntegrityUnknown::kReadFailure);
    CHECK(fs::remove(file));
    WriteFile(file, held);
    live.Save(0);
    CHECK(!live.Waits() && game.Shown(0) == (std::vector<int>{0, 0, 0, 0, int(kCheat)}));

    live.Create(5, CharacterClass::kWizard, "NEXT", 0);
    live.Play({5});
    const std::vector<uint8_t> broken{'{', '"', 'v'};
    std::vector<fs::path> aside;
    for (int n = 0; n < 8; ++n) aside.push_back(file.string() + ".bad" + (n ? std::to_string(n) : std::string()));
    WriteFile(file, broken);
    for (const fs::path& name : aside) WriteFile(name, newer);
    CHECK(live.Mark(live.Native(5), kCheat) == 0 && ReadFile(file) == broken);
    for (const fs::path& name : aside) CHECK(ReadFile(name) == newer && fs::remove(name));
    live.Cheat(5);
    CHECK(live.Waits() && ReadFile(aside[0]) == broken);
    live.Save(0);
    CHECK(game.Shown(0) == (std::vector<int>{0, 0, 0, 0, int(kCheat), int(kCheat)}));
}

uint64_t WallClockNow() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

void TestWaitingStagesAreSafe(const fs::path& root) {
    SlotGame game = HistoricalGame(root / "waiting_stages", kUsa, 3);
    CHECK(Recover(game) == 1);
    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "AMZN", 0);
    live.Play({4});
    const std::string native = live.Native(4);
    const character_sync::Campaign campaign = character_sync::LiveCampaign().value();
    const fs::path file = game.user / "stage_results_waiting.json";
    const auto entry = [&](int number, const char* account = "1001", unsigned flags = 0) {
        return combat::WaitingStage{account, game.key.title_id, game.key.save_dir, native, campaign, HeldStage(number, flags), 0};
    };
    const auto ids = [](const std::vector<BossBattleTelemetryStage>& stages) {
        std::set<std::string> out;
        for (const BossBattleTelemetryStage& stage : stages) out.insert(stage.id);
        return out;
    };
    const auto waiting = [&] {
        std::set<std::string> out;
        for (const combat::WaitingStage& kept : combat::ReadWaitingStages(game.user)) out.insert(kept.result.id);
        return out;
    };

    // Two accounts, and a result kept twice: one entry each, nothing sent while the save does not name the character.
    CHECK(combat::KeepWaitingStage(game.user, entry(0x1201)) && combat::KeepWaitingStage(game.user, entry(0x1201)));
    CHECK(combat::KeepWaitingStage(game.user, entry(0x1202, "2002")));
    CHECK((waiting() == std::set<std::string>{AdventureId(0x1201), AdventureId(0x1202)}));
    CHECK(combat::ResolveWaitingStages(game.user, "1001", false).empty() && waiting().size() == 2);

    // The process ends before the save: the next one finds the same file. Each account takes only its own.
    live.Save(0);
    live.Restart();
    CHECK(fs::exists(file));
    const combat::ResolvedStages mine = combat::ResolveWaitingStages(game.user, "1001", true);
    CHECK(mine.unnamed.empty() && ids(mine.named) == std::set<std::string>{AdventureId(0x1201)});
    CHECK(mine.named.size() == 1 && mine.named[0].save_integrity == 0 && mine.named[0].round == 17);
    CHECK(combat::ForgetWaitingStages(game.user, mine) && combat::ForgetWaitingStages(game.user, mine));
    CHECK((waiting() == std::set<std::string>{AdventureId(0x1202)}));
    const combat::ResolvedStages theirs = combat::ResolveWaitingStages(game.user, "2002", true);
    CHECK(ids(theirs.named) == std::set<std::string>{AdventureId(0x1202)} && combat::ForgetWaitingStages(game.user, theirs));
    CHECK(!fs::exists(file));

    // A stage played with a cheat stays ineligible when its character is named; so does a mark made before the save.
    CHECK(combat::KeepWaitingStage(game.user, entry(0x1203, "1001", BOSS_BATTLE_ATTEMPT_CHEAT_USED)));
    const combat::ResolvedStages cheated = combat::ResolveWaitingStages(game.user, "1001", true);
    CHECK(cheated.named.size() == 1 && cheated.named[0].save_integrity == 0);
    CHECK(cheated.named.size() == 1 &&
          boss_battle_telemetry_ineligible(cheated.named[0].save_integrity, cheated.named[0].attempt_flags, 0, 1) ==
              BOSS_BATTLE_INELIGIBLE_CHEAT_USED);
    CHECK(combat::ForgetWaitingStages(game.user, cheated));
    CHECK(combat::KeepWaitingStage(game.user, entry(0x1204)));
    game.Cheat(0, 4);
    const combat::ResolvedStages marked = combat::ResolveWaitingStages(game.user, "1001", true);
    CHECK(marked.named.size() == 1 && marked.named[0].save_integrity == int(kCheat));
    CHECK(marked.named.size() == 1 &&
          boss_battle_telemetry_ineligible(marked.named[0].save_integrity, marked.named[0].attempt_flags, 0, 1) ==
              BOSS_BATTLE_INELIGIBLE_SAVE_CHEATS);
    CHECK(combat::ForgetWaitingStages(game.user, marked) && !fs::exists(file));

    // An unreadable file is set aside, not overwritten; one of a newer version is left alone.
    const std::vector<uint8_t> broken{'{', '"', 'v', 'e', 'r', 's', 'i', 'o', 'n', '"', ':', '1', ',', '"', 'w', 'a', 'i'};
    WriteFile(file, broken);
    CHECK(combat::ReadWaitingStages(game.user).empty());
    CHECK(combat::KeepWaitingStage(game.user, entry(0x1205)) && waiting() == std::set<std::string>{AdventureId(0x1205)});
    CHECK(ReadFile(fs::path(file.string() + ".bad")) == broken);
    WriteFile(file, broken);
    CHECK(combat::ResolveWaitingStages(game.user, "1001", true).empty() && ReadFile(fs::path(file.string() + ".bad1")) == broken);
    CHECK(waiting().empty());
    const std::string newer = R"({"version":2,"waiting":[]})";
    const std::vector<uint8_t> newer_bytes(newer.begin(), newer.end());
    WriteFile(file, newer_bytes);
    CHECK(!combat::KeepWaitingStage(game.user, entry(0x1206)) && combat::ResolveWaitingStages(game.user, "1001", true).empty());
    CHECK(ReadFile(file) == newer_bytes);
    fs::remove(file);

    // A full file refuses the next result, which is then sent at once without a character; old ones expire.
    for (int n = 0; n < 64; ++n) CHECK(combat::KeepWaitingStage(game.user, entry(0x2000 + n), 1000));
    CHECK(!combat::KeepWaitingStage(game.user, entry(0x2100), 1000) && waiting().size() == 64);
    constexpr uint64_t kDay = 24ull * 3600 * 1000;
    CHECK(combat::ResolveWaitingStages(game.user, "1001", true, 1000 + 12 * kDay).named.size() == 64 && waiting().size() == 64);
    CHECK(combat::ResolveWaitingStages(game.user, "1001", true, 1000 + 14 * kDay).empty() && !fs::exists(file));
}

// The totals that wait for a save follow the same file rules as the stage results.
void TestWaitingTotalsAreSafe(const fs::path& root) {
    SlotGame game = SavedGame(root / "waiting_totals");
    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "TOTL", 0);
    live.Play({4});
    const std::string native = live.Native(4);
    const character_sync::Campaign campaign = character_sync::LiveCampaign().value();
    const fs::path file = game.user / "combat_statistics_waiting.json";
    const auto entry = [&](int number) {
        combat::WaitingTotals totals;
        totals.adventure = AdventureId(number);
        totals.title_id = game.key.title_id;
        totals.save_dir = game.key.save_dir;
        totals.native = native;
        totals.klass = int(CharacterClass::kAmazon);
        combat::At(totals.totals, combat::Metric::kTotalDamage) = 10;
        totals.eligible = true;
        totals.campaign = campaign;
        return totals;
    };
    const auto waiting = [&] { return combat::ReadWaitingTotals(game.user).size(); };

    CHECK(combat::KeepWaitingTotals(game.user, entry(0x3001)) && combat::KeepWaitingTotals(game.user, entry(0x3001)) && waiting() == 1);
    const std::vector<uint8_t> broken{'{', '"', 'v', 'e', 'r'};
    WriteFile(file, broken);
    CHECK(combat::KeepWaitingTotals(game.user, entry(0x3002)) && waiting() == 1);
    CHECK(ReadFile(fs::path(file.string() + ".bad")) == broken);
    WriteFile(file, broken);
    CHECK(combat::ResolveWaitingTotals(game.user, true).empty() && !fs::exists(file) && ReadFile(fs::path(file.string() + ".bad1")) == broken);

    const std::string text = R"({"version":2,"waiting":[]})";
    const std::vector<uint8_t> newer(text.begin(), text.end());
    WriteFile(file, newer);
    const combat::ResolvedTotals handed{AdventureId(0x3003), {}, true};
    CHECK(!combat::KeepWaitingTotals(game.user, entry(0x3003)) && combat::ResolveWaitingTotals(game.user, true).empty());
    CHECK(!combat::ForgetWaitingTotals(game.user, std::span(&handed, 1)) && ReadFile(file) == newer);
    fs::remove(file);

    // Two processes at once: neither loses what the other keeps.
    std::atomic<int> written{0};
    std::vector<std::thread> writers;
    for (int writer = 0; writer < 2; ++writer)
        writers.emplace_back([&, writer] {
            for (int n = 0; n < 6; ++n)
                for (int attempt = 0; attempt < 20; ++attempt)
                    if (combat::KeepWaitingTotals(game.user, entry(0x3100 + writer * 16 + n))) {
                        ++written;
                        break;
                    }
        });
    for (std::thread& writer : writers) writer.join();
    CHECK(written == 12 && waiting() == 12);
    for (int n = 0; n < 52; ++n) CHECK(combat::KeepWaitingTotals(game.user, entry(0x3200 + n)));
    CHECK(!combat::KeepWaitingTotals(game.user, entry(0x3300)) && waiting() == 64);
}

// The result of a campaign that was left unsaved is never given to the character a later campaign saves.
void TestWaitingStageNeverMovesToAnotherCharacter(const fs::path& root) {
    SlotGame game = SavedGame(root / "waiting_switch");
    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "SWCH", 0);
    live.Play({4});
    const std::string native = live.Native(4);
    const combat::WaitingStage stage{"1001", game.key.title_id, game.key.save_dir, native, character_sync::LiveCampaign().value(), HeldStage(0x1301), 0};
    CHECK(combat::KeepWaitingStage(game.user, stage));
    CHECK(live.Begin(0, 7, "NEWG"));
    live.Save(0);
    const combat::ResolvedStages resolved = combat::ResolveWaitingStages(game.user, "1001", false);
    CHECK(resolved.named.empty() && resolved.unnamed.size() == 1 && resolved.unnamed[0].save_integrity == -1);
    CHECK(resolved.unnamed.size() == 1 &&
          (boss_battle_telemetry_ineligible(-1, resolved.unnamed[0].attempt_flags, 0, 1) & BOSS_BATTLE_INELIGIBLE_INTEGRITY_UNKNOWN));
    CHECK(combat::ForgetWaitingStages(game.user, resolved) && combat::ReadWaitingStages(game.user).empty());
}

// A resolved result survives a crash before delivery, a refused connection and a lost answer, and counts once.
void TestStageDeliverySurvivesFailures(const fs::path& root, const char* url) {
    using boss_telemetry::Consent;
    SlotGame game = HistoricalGame(root / (*url ? "stage_delivery_worker" : "stage_delivery_model"), kUsa, 3);
    CHECK(Recover(game) == 1);
    TowerNetwork network;
    network.url = url;
    network.user = game.user;
    network.identity = net::load_identity(game.user);
    CHECK(network.identity.ok());
    const Consent consent{false, true};
    uint64_t now = 100000;
    const auto start = [&] {
        boss_telemetry::Queue queue(game.user / boss_telemetry::kQueueFile, network.identity.account);
        queue.Load(now, consent);
        return std::make_unique<boss_telemetry::Sender>(
            std::move(queue), [&](const std::vector<net::Json>& events) { return network.Send(events); }, "2.1.0", [&] { return now; }, consent);
    };
    BossBattleTelemetryStage stage = HeldStage(0x1401);
    stage.save_integrity = 0;
    std::unique_ptr<boss_telemetry::Sender> sender = start();
    sender->PublishStage(stage);
    CHECK(sender->Settle());
    sender.reset();

    // The process died after the results were queued on disk and before they were sent.
    sender = start();
    CHECK(sender->pending() == 1);
    network.refuse = 1;
    network.lose_answers = 1;
    for (int turn = 0; turn < 8; ++turn) {
        sender->Step();
        now += 3600 * 1000;
    }
    CHECK(sender->pending() == 0 && network.StagesCleared() == 1);
    sender->PublishStage(stage);
    sender->Step();
    CHECK(sender->pending() == 0 && network.StagesCleared() == 1);
}

// LEGACY-INTEGRITY-VALIDATION-FIX-F9C4B7: a result is the same one when its id has the same text, wherever it is in memory.
void TestStageIdsAreComparedByContent(const fs::path& root, const char* url) {
    using boss_telemetry::Consent;
    SlotGame game = SavedGame(root / (*url ? "stage_ids_worker" : "stage_ids_model"));
    TowerNetwork network;
    network.url = url;
    network.user = game.user;
    network.identity = net::load_identity(game.user);
    CHECK(network.identity.ok());
    const std::string account = network.Account();
    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "IDAM", 0);
    live.Play({4});
    const std::string native = live.Native(4);
    const character_sync::Campaign campaign = character_sync::LiveCampaign().value();
    const auto keep = [&](const BossBattleTelemetryStage& stage) {
        return combat::KeepWaitingStage(game.user, {account, game.key.title_id, game.key.save_dir, native, campaign, stage, 0});
    };
    const auto stage_of = [](const std::string& id) {
        BossBattleTelemetryStage stage = HeldStage(0);
        std::snprintf(stage.id, sizeof(stage.id), "%s", id.c_str());
        return stage;
    };
    const auto waiting = [&] {
        std::vector<std::string> ids;
        for (const combat::WaitingStage& kept : combat::ReadWaitingStages(game.user)) ids.emplace_back(kept.result.id);
        std::ranges::sort(ids);
        return ids;
    };
    const auto listed = [&] {
        std::string text = "  waiting:";
        for (const std::string& id : waiting()) text += ' ' + id;
        return text;
    };

    const std::string first(32, 'a'), same_prefix = std::string(31, 'a') + 'b', same_suffix = 'b' + std::string(31, 'a');
    const std::vector<std::string> all{first, same_prefix, same_suffix};
    const BossBattleTelemetryStage original = stage_of(first), copy = stage_of(first);
    CHECK(static_cast<const void*>(original.id) != static_cast<const void*>(copy.id) && keep(original) && keep(copy));
    CHECK_DETAIL(waiting() == std::vector<std::string>{first}, listed());
    CHECK(keep(stage_of(same_prefix)) && keep(stage_of(same_suffix)));
    CHECK_DETAIL(waiting() == all, listed());
    BossBattleTelemetryStage unterminated = HeldStage(0);
    std::ranges::fill(unterminated.id, 'a');
    CHECK(!keep(unterminated) && !keep(stage_of(first.substr(1))) && waiting() == all);

    live.Save(0);
    live.Restart();
    CHECK(keep(stage_of(first)) && keep(stage_of(same_prefix)));
    CHECK_DETAIL(waiting() == all, listed());

    const Consent consent{false, true};
    uint64_t now = 100000;
    boss_telemetry::Delivery last;
    const auto start = [&] {
        boss_telemetry::Queue queue(game.user / boss_telemetry::kQueueFile, network.identity.account);
        queue.Load(now, consent);
        return std::make_unique<boss_telemetry::Sender>(
            std::move(queue), [&](const std::vector<net::Json>& events) { return last = network.Send(events); }, "2.1.0", [&] { return now; }, consent);
    };
    // Turn 0 loses the lobby's answer and restarts before the retry; turn 1 hands the same results over again.
    network.lose_answers = 1;
    for (int turn = 0; turn < 2; ++turn) {
        const combat::ResolvedStages stages = combat::ResolveWaitingStages(game.user, account, true);
        CHECK(stages.unnamed.empty() && stages.named.size() == all.size());
        std::unique_ptr<boss_telemetry::Sender> sender = start();
        for (const BossBattleTelemetryStage& stage : stages.named) sender->PublishStage(stage);
        sender->Step();
        if (turn == 0) {
            CHECK_DETAIL(sender->pending() == all.size(), "  queued " + std::to_string(sender->pending()) + "; lobby: " + TextOf(last));
            sender.reset();
            now += boss_telemetry::kRetryMaxMs + 1;
            sender = start();
            sender->Step();
        }
        const int64_t cleared = network.StagesCleared();
        CHECK_DETAIL(sender->pending() == 0 && cleared == 3, "  queued " + std::to_string(sender->pending()) + ", Stages Cleared expected 3, received " +
                                                                 std::to_string(cleared) + "; lobby: " + TextOf(last));
        if (turn) CHECK(combat::ForgetWaitingStages(game.user, stages) && waiting().empty());
    }
}

// What `work` prints, through a file under `folder`; failed checks go to stderr.
std::string Printed(const fs::path& folder, const std::function<void()>& work) {
    const fs::path log = folder / "printed.txt";
    std::fflush(stdout);
    const int saved = ::dup(1);
    if (saved < 0 || !std::freopen(log.string().c_str(), "w", stdout)) return {};
    work();
    std::fflush(stdout);
    ::dup2(saved, 1);
    ::close(saved);
    const std::vector<uint8_t> text = ReadFile(log);
    return std::string(text.begin(), text.end());
}

// RELEASE-2.2.0-VALIDATION-FAILURES-D8C4F9: the running game asks for a character no save holds yet. Only its waiting cheats
// know it, so each state of their file gives its own answer, and asking writes nothing and waits for no lock.
void TestLiveCharacterAsksItsWaitingCheats(const fs::path& root) {
    SlotGame game = SavedGame(root / "live_waiting");
    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "LIVE", 0);
    live.Play({4});
    const std::string native = live.Native(4);
    const fs::path file = PendingIntegrityPath(game.user), store = CharacterIntegrityStorePath(game.user);
    const std::vector<uint8_t> marks = ReadFile(store);
    const auto asked = [&](int expected, IntegrityUnknown why) {
        int integrity = 0;
        const std::string text = Printed(root, [&] { integrity = game.Runtime(native); });
        const bool told = text.find(IntegrityUnknownText(why)) != std::string::npos;
        CHECK_DETAIL(integrity == expected && told == (why != IntegrityUnknown::kNone), std::to_string(integrity) + " " + text);
    };
    CHECK(!live.Waits());
    asked(-1, IntegrityUnknown::kNone);
    live.Cheat(4);
    const std::vector<uint8_t> held = ReadFile(file);
    asked(int(kCheat), IntegrityUnknown::kNone);
    CHECK(WithCharacterFileLock(store, [&] {
        asked(int(kCheat), IntegrityUnknown::kNone);
        return true;
    }));
    const struct { const char* text; IntegrityUnknown why; } states[] = {
        {R"({"version":1,"saves":{}})", IntegrityUnknown::kNone},
        {R"({"version":2,"saves":{}})", IntegrityUnknown::kNewerVersion},
        {R"({"version":1,"sav)", IntegrityUnknown::kStoreUnreadable},
        {"", IntegrityUnknown::kStoreUnreadable},
    };
    for (const auto& state : states) {
        const std::string_view text = state.text;
        const std::vector<uint8_t> bytes(text.begin(), text.end());
        WriteFile(file, bytes);
        // Told once per reason: the two damaged files are the same one to the log.
        if (text.empty()) CHECK(game.Runtime(native) == -1);
        else asked(-1, state.why);
        CHECK(ReadFile(file) == bytes && !fs::exists(file.string() + ".bad"));
    }
    CHECK(fs::remove(file));
    MakeUnreadable(file);
    asked(-1, IntegrityUnknown::kReadFailure);
    CHECK(fs::remove(file));
    WriteFile(file, held);
    asked(int(kCheat), IntegrityUnknown::kNone);
    CHECK(ReadFile(file) == held && ReadFile(store) == marks);
    live.Save(0);
    asked(int(kCheat), IntegrityUnknown::kNone);
    CHECK(!live.Waits());
}

// RELEASE-2.2.0-FINAL-CLOSURE-F8D3C6: a stage whose character is not saved yet waits for the save. A busy or failing file
// only delays it; what can never wait is sent once, unranked, with the reason in the log, and touches no other result.
void TestStageThatCannotWait(const fs::path& root, const char* url) {
    using boss_telemetry::Consent;
    using combat::StageRefusal;
    SlotGame game = SavedGame(root / (*url ? "stage_refused_worker" : "stage_refused_model"));
    TowerNetwork network;
    network.url = url;
    network.user = game.user;
    network.identity = net::load_identity(game.user);
    CHECK(network.identity.ok());
    LiveGame live(game);
    CHECK(live.Load(0));
    live.Create(4, CharacterClass::kAmazon, "WAIT", 0);
    live.Play({4});
    const std::string native = live.Native(4), account = network.Account();
    const character_sync::Campaign campaign = character_sync::LiveCampaign().value();
    const fs::path file = game.user / "stage_results_waiting.json", blocked = game.user / "stage_results_waiting.tmp";
    const auto entry = [&](const BossBattleTelemetryStage& stage, const std::string& owner) {
        return combat::WaitingStage{owner, game.key.title_id, game.key.save_dir, native, campaign, stage, 0};
    };
    const auto waiting = [&] {
        std::set<std::string> ids;
        for (const combat::WaitingStage& kept : combat::ReadWaitingStages(game.user)) ids.insert(kept.result.id);
        return ids;
    };
    const auto block_writes = [&] { fs::create_directories(blocked / "in the way"); };

    const Consent consent{false, true};
    uint64_t now = 100000;
    auto keeper = std::make_unique<combat::StageKeeper>(game.user);
    boss_telemetry::Queue queue(game.user / boss_telemetry::kQueueFile, network.identity.account);
    queue.Load(now, consent);
    boss_telemetry::Sender sender(
        std::move(queue), [&](const std::vector<net::Json>& events) { return network.Send(events); }, "2.2.0", [&] { return now; }, consent);
    sender.SetStageHold([&](const BossBattleTelemetryStage& stage) { return keeper->Keep(entry(stage, account)); });
    const auto finish = [&](int number) { return Printed(game.user, [&] { sender.StageFinished(HeldStage(number)); }); };
    const auto told = [](const std::string& log, StageRefusal why) {
        return log.find(combat::StageRefusalText(why)) != std::string::npos && log.find("does not rank") != std::string::npos;
    };

    // Another process is writing the file, then the folder refuses the write: both stay in memory and are kept later.
    CHECK(WithCharacterFileLock(file, [&] {
        const std::string log = finish(0x1801) + finish(0x1801);
        CHECK_DETAIL(log.find(combat::StageRefusalText(StageRefusal::kNotWritten)) != std::string::npos && !told(log, StageRefusal::kNotWritten), log);
        CHECK(keeper->Retry(false).empty() && keeper->in_memory() == 1);
        return true;
    }));
    CHECK(waiting().empty() && sender.Settle() && sender.pending() == 0);
    CHECK(keeper->Retry(false).empty() && keeper->in_memory() == 0 && waiting() == std::set<std::string>{AdventureId(0x1801)});
    block_writes();
    finish(0x1802);
    CHECK(keeper->Retry(false).empty() && keeper->in_memory() == 1 && waiting() == std::set<std::string>{AdventureId(0x1801)});
    fs::remove_all(blocked);
    CHECK(keeper->Retry(false).empty() && keeper->in_memory() == 0 && sender.Settle() && sender.pending() == 0);
    const std::set<std::string> kept{AdventureId(0x1801), AdventureId(0x1802)};
    CHECK(waiting() == kept);

    // Refused for good, one reason after the other. The file is left as it was and the result is sent without a credit.
    const std::vector<uint8_t> two = ReadFile(file);
    const std::string future = R"({"version":2,"waiting":[]})";
    const std::vector<uint8_t> newer(future.begin(), future.end()), broken{'{', '"', 'v'};
    std::vector<fs::path> aside;
    for (int n = 0; n < 8; ++n) aside.push_back(file.string() + ".bad" + (n ? std::to_string(n) : std::string()));
    const auto refused = [&](int number, StageRefusal why) {
        const std::vector<uint8_t> before = ReadFile(file);
        const std::string log = finish(number);
        CHECK_DETAIL(told(log, why), "  expected: " + std::string(combat::StageRefusalText(why)) + "; printed: " + log);
        CHECK(keeper->in_memory() == 0 && sender.Settle() && sender.pending() == 1 && ReadFile(file) == before);
        sender.Step();
        CHECK(sender.pending() == 0);
    };
    WriteFile(file, newer);
    refused(0x1803, StageRefusal::kUnusable);
    for (const fs::path& name : aside) WriteFile(name, broken);
    WriteFile(file, broken);
    refused(0x1804, StageRefusal::kUnusable);
    for (const fs::path& name : aside) CHECK(ReadFile(name) == broken && fs::remove(name));
    WriteFile(file, two);
    for (int n = 0; n < 62; ++n) CHECK(combat::KeepWaitingStage(game.user, entry(HeldStage(0x1900 + n), "other")));
    CHECK(waiting().size() == 64);
    refused(0x1805, StageRefusal::kFull);
    StageRefusal why = StageRefusal::kNone;
    BossBattleTelemetryStage unnamed = HeldStage(0);
    unnamed.id[0] = 0;
    CHECK(!combat::KeepWaitingStage(game.user, entry(unnamed, account), 0, &why) && why == StageRefusal::kInvalid);
    CHECK(network.StagesCleared() == 0);

    // The game ends while the folder still refuses the write: what is in memory is queued as it is, and nothing is sent
    // twice. One the file takes at the last moment waits for the next process.
    WriteFile(file, two);
    block_writes();
    finish(0x1806);
    Printed(game.user, [&] {
        for (const BossBattleTelemetryStage& stage : keeper->Retry(true)) sender.PublishStage(stage);
    });
    CHECK(keeper->in_memory() == 0 && keeper->Retry(true).empty() && sender.Settle() && sender.pending() == 1);
    finish(0x1807);
    fs::remove_all(blocked);
    CHECK(keeper->Retry(true).empty() && keeper->in_memory() == 0);
    keeper = std::make_unique<combat::StageKeeper>(game.user);
    sender.Step();
    CHECK(sender.pending() == 0 && network.StagesCleared() == 0);

    // The save names the character: the three that waited are credited once each.
    live.Save(0);
    live.Restart();
    const combat::ResolvedStages stages = combat::ResolveWaitingStages(game.user, account, true);
    CHECK(stages.unnamed.empty() && stages.named.size() == 3);
    for (int turn = 0; turn < 2; ++turn) {
        for (const BossBattleTelemetryStage& stage : stages.named) sender.PublishStage(stage);
        sender.Step();
        now += boss_telemetry::kRetryMaxMs + 1;
    }
    CHECK(sender.pending() == 0 && combat::ForgetWaitingStages(game.user, stages) && !fs::exists(file));
    const int64_t cleared = network.StagesCleared();
    CHECK_DETAIL(cleared == 3, "  Stages Cleared expected 3, received " + std::to_string(cleared));
}

// LEGACY-INTEGRITY-MIGRATION-SAFETY-C9F3A7: what the lobby holds about a character is never lowered by the local file.
void TestRestoredMarksStayOnTheLobby(const fs::path& root, const char* url) {
    using boss_telemetry::Consent;
    SlotGame game = HistoricalGame(root / (*url ? "restored_worker" : "restored_model"), kUsa, 3);
    const fs::path store = CharacterIntegrityStorePath(game.user);
    const std::vector<uint8_t> historical = ReadFile(store);
    CHECK(Recover(game) == 1);
    const std::vector<std::string> ids = game.Ids(0);
    TowerNetwork network;
    network.url = url;
    network.user = game.user;
    network.identity = net::load_identity(game.user);
    CHECK(network.identity.ok());
    const Consent consent{false, true};
    const auto send = [&](const std::string& id, int64_t amount, int adventure) -> std::string {
        combat::Record record{id, ClassOfCharacter(game.user, id), {}};
        for (const combat::Metric metric : combat::kMetrics) combat::At(record.totals, metric) = amount;
        net::Json event = combat::BatchOf(std::span(&record, 1), AdventureId(adventure));
        boss_telemetry::Stamp(event, consent, 1);
        const boss_telemetry::Delivery answer = network.Send(std::vector<net::Json>{event});
        if (answer.results.size() != 1) return TextOf(answer);
        const auto& result = answer.results[0];
        return result.reason.empty() ? result.status : result.status + '/' + result.reason;
    };
    MarkCharacter(game, 2, kCheat);
    CHECK(send(ids[2], 50, 0x1501) == "rejected/integrity" && send(ids[3], 60, 0x1502) == "accepted");

    // The old file comes back with the last-marks file: the local view and the lobby agree.
    WriteFile(store, historical);
    CHECK(game.Shown(0) == (std::vector<int>{int(kCheat), 0, int(kCheat), 0}));
    CHECK(send(ids[2], 70, 0x1503) == "rejected/integrity");

    // Everything local is gone: the character reads clean here, and the lobby keeps what it was told.
    fs::remove(WitnessOf(game));
    WriteFile(store, historical);
    CHECK(game.Shown(0) == kOneCheaterShown);
    CHECK(send(ids[2], 80, 0x1504) == "rejected/integrity" && send(ids[3], 90, 0x1505) == "accepted");
}

int main() {
    const PrivateTemp temp("dcp-character-integrity-tests");
    const fs::path root = fs::temp_directory_path() / "dcp_character_integrity_tests";
    fs::create_directories(root);
    struct Group {
        const char* name;
        void (*run)(const fs::path&);
        bool needs_lobby = false;
    };
    const char* lobby = std::getenv("DCP_TEST_LOBBY");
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
        {"integrity-slot-divergence-c8e4b2", [](const fs::path& r) {
             TestSaveAsKeepsEachCharacter(r);
             TestCopyFoundLate(r);
             TestCopiedCharacterRanks(r);
             TestEarlierCopiesJoin(r);
             TestUnrelatedCharactersStayApart(r);
         }},
        {"integrity-final-fix-d9a7e3", [](const fs::path& r) {
             TestNewGameInheritsNothing(r);
             TestImportsKeepOrSeparateCharacters(r);
             TestUnattributedCheatReachesOnlyPlayers(r);
             TestSharedIdentityCheatFollowsThePlayer(r);
         }},
        {"integrity-last-gaps-b4f8c2", [](const fs::path& r) {
             TestLiveCampaignGenerations(r);
             TestNewGameBeforeItsFirstSave(r);
             TestFirstSaveReachesItsOwnCharacters(r);
             TestUnsavedCampaignLeavesNothing(r);
             TestWaitingTotalsCountOnce(r);
             TestEvolvingIsNotCheating(r);
             TestRepeatedIdentityIsTheCampaignsOwn(r);
             TestCampaignsWithoutFirstCompanions(r);
         }},
        {"integrity-coverage-e7b4d9", [](const fs::path& r) {
             TestRenamesNeverMoveAMark(r);
             TestPlayerReportSequence(r);
             TestInterruptedPersistence(r);
             TestFloorsRankByEachCharactersIntegrity(r);
         }},
        {"integrity-rename-f3a8c7", [](const fs::path& r) { TestRenamesWithoutHistory(r); }},
        {"integrity-tower-model", [](const fs::path& r) { TestTowerOfMirages(r, ""); }},
        {"integrity-legacy-recovery-e8c4f7", [](const fs::path& r) {
             TestHistoryIsRecovered(r);
             TestProofOutlivesRecovery(r);
             TestUnreadableStoresAreNotRecovered(r);
             TestInterruptedRecovery(r);
             TestRecoveredResultsRank(r, "");
         }},
        {"integrity-migration-safety-c9f3a7", [](const fs::path& r) {
             TestEveryMigratedVersionIsKept(r);
             TestBackupsAreNeverReplaced(r);
             TestStorageFailureKeepsWaitingResults(r);
             TestInterruptedMigrationCompletes(r);
             TestRestoredFileDoesNotRecoverAgain(r);
             TestLastMarksOutliveTheFile(r);
             TestWaitingCheatsAreSafe(r);
             TestLiveCharacterAsksItsWaitingCheats(r);
             TestWaitingStagesAreSafe(r);
             TestWaitingTotalsAreSafe(r);
             TestWaitingStageNeverMovesToAnotherCharacter(r);
             TestStageDeliverySurvivesFailures(r, "");
             TestStageIdsAreComparedByContent(r, "");
             TestStageThatCannotWait(r, "");
             TestRestoredMarksStayOnTheLobby(r, "");
         }},
        {"integrity-tower-worker", [](const fs::path& r) { TestTowerOfMirages(r, std::getenv("DCP_TEST_LOBBY")); }, true},
        {"integrity-migration-safety-worker", [](const fs::path& r) {
             TestStageDeliverySurvivesFailures(r, std::getenv("DCP_TEST_LOBBY"));
             TestStageIdsAreComparedByContent(r, std::getenv("DCP_TEST_LOBBY"));
             TestStageThatCannotWait(r, std::getenv("DCP_TEST_LOBBY"));
             TestRestoredMarksStayOnTheLobby(r, std::getenv("DCP_TEST_LOBBY"));
         }, true},
        {"integrity-legacy-recovery-worker", [](const fs::path& r) { TestRecoveredResultsRank(r, std::getenv("DCP_TEST_LOBBY")); }, true},
    };
    for (const Group& group : groups) {
        if (group.needs_lobby && (!lobby || !*lobby)) {
            std::printf("GROUP|%s|SKIP|no development lobby (DCP_TEST_LOBBY)\n", group.name);
            continue;
        }
        const int before = g_failures;
        group.run(root);
        std::printf("GROUP|%s|%s\n", group.name, g_failures == before ? "PASS" : "FAIL");
    }
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
