#include "character_sync.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <system_error>

#include "difficulty.h"
#include "net/crypto.h"
#include "save_data.h"
#include "save_backup.h"
#include "save_discovery.h"
#include "character_integrity.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace dcp::character_sync {
namespace {

constexpr const char* kClassWire[] = {"fighter", "amazon", "elf", "dwarf", "sorceress", "wizard"};

const char* DifficultyWire(int raw) {
    switch (dcp_difficulty_of(raw)) {
    case DCP_DIFFICULTY_NORMAL: return "normal";
    case DCP_DIFFICULTY_HARD: return "hard";
    case DCP_DIFFICULTY_INFERNAL: return "infernal";
    case DCP_DIFFICULTY_ULTIMATE: return "ultimate";
    default: return nullptr;
    }
}

} // namespace

const char* ClassWire(int klass) {
    return klass >= 0 && klass < int(std::size(kClassWire)) ? kClassWire[klass] : nullptr;
}

std::optional<std::string> IdentityOf(std::span<const uint8_t, 18> bytes, int klass) {
    if (!ClassWire(klass)) return std::nullopt;
    std::array<uint8_t, 17> key{};
    std::copy_n(bytes.begin(), 6, key.begin());
    std::copy(bytes.begin() + 8, bytes.end(), key.begin() + 6);
    const auto all = [&](uint8_t v) { return std::all_of(key.begin(), key.end() - 1, [v](uint8_t b) { return b == v; }); };
    if (all(0) || all(0xCC)) return std::nullopt;
    key.back() = static_cast<uint8_t>(klass);
    const net::Digest digest = net::sha256(key.data(), key.size());
    return net::hex_encode(digest.data(), digest.size()).substr(0, 32);
}

namespace {

using net::Json;

struct LineageRow {
    std::string native, digest, id;
    size_t offset = 0;
    bool legacy = false;
    bool born_elsewhere = false; // created in another DATA slot, so the game copied it here
    bool linked = false;         // read from a ledger whose copies were already linked
    std::string name = {};       // only of a record read now
    size_t birth_slot = kDataSlotCount; // only of a record read now
};
using Rows = std::vector<LineageRow>;

size_t DataSlotOf(size_t offset) { return offset / kDataSlotStride; }

// The identity block's last byte is the DATA slot the character was created in; a copy keeps it.
size_t BirthSlotOf(const SaveModel& model, size_t offset) {
    const uint8_t birth = model.bytes()[offset + kCharIdentity + kCharIdentityBytes - 1];
    return birth < kDataSlotCount ? birth : kDataSlotCount;
}

bool BornElsewhere(const SaveModel& model, size_t offset) {
    const size_t birth = BirthSlotOf(model, offset);
    return birth < kDataSlotCount && birth != DataSlotOf(offset);
}

std::string RootOf(const CopyMap& copies, std::string_view id) {
    const auto it = copies.find(id);
    return it == copies.end() ? std::string(id) : it->second;
}

void LinkCopy(CopyMap& copies, const std::string& id, const std::string& root) {
    const std::string joined = RootOf(copies, id);
    if (joined == root) return;
    for (auto& [copy, target] : copies)
        if (target == joined) target = root;
    copies[joined] = root;
}

bool IsHex(std::string_view value, size_t size) {
    return value.size() == size && std::ranges::all_of(value, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::string DigestOf(std::span<const uint8_t> bytes) {
    const net::Digest digest = net::sha256(bytes.data(), bytes.size());
    return net::hex_encode(digest.data(), digest.size());
}

std::string Origin(const DiscoveredSave& save) {
    const auto user = save.save0_path.parent_path().parent_path().parent_path().filename().generic_string();
    return user + "/" + save.title_id + "/" + save.dir_name;
}

std::string FileIdentity(const std::filesystem::path& path) {
    if (path.empty()) return {};
#ifdef _WIN32
    const HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info);
    CloseHandle(handle);
    if (!ok) return {};
    return std::to_string(info.dwVolumeSerialNumber) + ':' + std::to_string(info.nFileIndexHigh) +
           ':' + std::to_string(info.nFileIndexLow);
#else
    struct stat info{};
    if (stat(path.c_str(), &info) != 0) return {};
    return std::to_string(info.st_dev) + ':' + std::to_string(info.st_ino);
#endif
}

using Playthroughs = std::array<Playthrough, kDataSlotCount>;
constexpr char kAfterFirstCompanions[] = "0000001d";
constexpr size_t kMaxCompanions = 80;
constexpr int kPlaythroughProof = 3;
// A campaign that started over and has played longer than this may be an older save put back.
constexpr uint32_t kNewGameSeconds = 2 * 60 * 60;
constexpr ptrdiff_t kLiveHeader = 0x50;
static_assert(kLivePlayDataSize == kDataSlotStride);

using SlotContinuity = std::array<std::array<Continuity, kDataSlotCount>, kDataSlotCount>;

uint32_t U32At(std::span<const uint8_t> bytes, size_t at) {
    return uint32_t(bytes[at]) | uint32_t(bytes[at + 1]) << 8 | uint32_t(bytes[at + 2]) << 16 | uint32_t(bytes[at + 3]) << 24;
}

// `base` is where the DATA slot's file image starts: before the working play data, which has no file header.
Playthrough PlaythroughAt(std::span<const uint8_t> bytes, ptrdiff_t base) {
    const auto at = [base](size_t offset) { return size_t(base + ptrdiff_t(offset)); };
    Playthrough out;
    out.created = U32At(bytes, at(kDataSlotCreatedOffset));
    for (size_t i = kCharacterCount; i < kRosterCount; ++i) {
        const size_t record = at(kCharacterOffset + i * kCharacterStride);
        const auto identity = bytes.subspan(record + kCharIdentity, kCharIdentityBytes);
        const uint32_t number = U32At(identity, 12);
        if (bytes[record + kCharClass] >= kCharacterClasses.size() || number == 0 || number == UINT32_MAX ||
            number == kEmptyRecordFill) continue;
        std::vector<uint8_t> console(identity.begin(), identity.begin() + 6), who{bytes[record + kCharClass], identity[16]};
        console.insert(console.end(), identity.begin() + 8, identity.begin() + 12);
        console.push_back(identity[17]);
        const auto name = bytes.subspan(record + kCharName, 2 * kCharNameBytes);
        who.insert(who.end(), name.begin(), name.end());
        char key[9];
        std::snprintf(key, sizeof(key), "%08x", unsigned(number));
        out.companions.emplace(key + DigestOf(console).substr(0, 8), DigestOf(who).substr(0, 12));
    }
    return out;
}

Playthroughs PlaythroughsOf(const SaveModel& model) {
    Playthroughs out;
    for (size_t slot = 0; slot < kDataSlotCount; ++slot)
        out[slot] = PlaythroughAt(model.bytes(), ptrdiff_t(model.slots()[slot].base_offset));
    return out;
}

uint32_t PlayTimeOf(const SaveModel& model, size_t slot) {
    return U32At(model.bytes(), model.slots()[slot].base_offset + kDataSlotPlayTimeOffset);
}

Continuity Compare(const Playthrough& a, const Playthrough& b) {
    int shared = 0, conflicts = 0;
    for (const auto& [key, who] : a.companions) {
        const auto it = b.companions.find(key);
        if (it != b.companions.end()) ++(it->second == who ? shared : conflicts);
    }
    if (shared >= kPlaythroughProof && shared > conflicts) return Continuity::kSame;
    return conflicts >= kPlaythroughProof && conflicts > shared ? Continuity::kDifferent : Continuity::kUnknown;
}

// A playthrough long enough to have replaced its first companions leaves none to compare a New Game's with.
bool Restarted(const Playthrough& before, const Playthrough& now) {
    if (now.created == 0 || now.created >= before.created) return false;
    const auto first = std::ranges::count_if(now.companions, [&](const auto& entry) {
        return entry.first < kAfterFirstCompanions && !before.companions.contains(entry.first);
    });
    return first >= kPlaythroughProof;
}

// How the DATA slots of a save relate to each other and to the save the ledger last saw in the container.
struct Evidence {
    SlotContinuity now{}, before{}; // [DATA slot now][the other DATA slot]
    Playthroughs slots;             // with the companions seen earlier in the same playthrough
    bool proven_only = false;       // another file took the save's place: only a shared playthrough continues a character
    std::array<bool, kDataSlotCount> doubtful{}; // started over, but too long ago to be surely a New Game
};

Playthroughs ReadPlaythroughs(const Json& snapshot) {
    Playthroughs out;
    const auto& stored = snapshot["slots"].items();
    if (stored.size() != out.size()) return out;
    for (size_t slot = 0; slot < out.size(); ++slot) {
        out[slot].created = uint32_t(stored[slot]["created"].as_int());
        for (const auto& [key, who] : stored[slot]["companions"].members())
            if (IsHex(key, 16) && IsHex(who.as_string(), 12)) out[slot].companions.emplace(key, who.as_string());
    }
    return out;
}

Evidence EvidenceOf(const SaveModel& model, const Json& earlier, bool proven_only = false) {
    Evidence evidence;
    evidence.proven_only = proven_only;
    evidence.slots = PlaythroughsOf(model);
    const Playthroughs now = evidence.slots, before = ReadPlaythroughs(earlier);
    for (size_t slot = 0; slot < kDataSlotCount; ++slot) {
        for (size_t other = 0; other < kDataSlotCount; ++other) {
            evidence.now[slot][other] = slot == other ? Continuity::kSame : Compare(now[slot], now[other]);
            Continuity& relation = evidence.before[slot][other];
            relation = Compare(now[slot], before[other]);
            if (relation == Continuity::kUnknown && slot == other && Restarted(before[other], now[slot])) {
                relation = Continuity::kDifferent;
                evidence.doubtful[slot] = PlayTimeOf(model, slot) > kNewGameSeconds;
            }
            if (relation != Continuity::kSame) continue;
            auto& companions = evidence.slots[slot].companions;
            companions.insert(before[other].companions.begin(), before[other].companions.end());
        }
        auto& companions = evidence.slots[slot].companions;
        while (companions.size() > kMaxCompanions) {
            const auto oldest = companions.lower_bound(kAfterFirstCompanions);
            if (oldest == companions.end()) break;
            companions.erase(oldest);
        }
    }
    // Companions two DATA slots had earlier tell them apart when the ones they have now do not.
    for (size_t slot = 0; slot < kDataSlotCount; ++slot)
        for (size_t other = 0; other < kDataSlotCount; ++other)
            if (evidence.now[slot][other] == Continuity::kUnknown)
                evidence.now[slot][other] = Compare(evidence.slots[slot], evidence.slots[other]);
    return evidence;
}

bool ValidSave(const DiscoveredSave& save) {
    return ProTitleInfo(save.title_id) && save.error.empty() && save.model.valid();
}

std::string NewId() {
    std::array<uint8_t, 16> bytes{};
    return net::random_bytes(bytes.data(), bytes.size()) ? "l" + net::hex_encode(bytes.data(), bytes.size()) : "";
}

std::optional<Rows> ReadRows(const Json& snapshot) {
    const auto& data = snapshot["rows"];
    if (!IsHex(snapshot["digest"].as_string(), 64) || !data.is_array() ||
        data.size() > kDataSlotCount * kCharacterCount) return std::nullopt;
    Rows rows;
    std::set<size_t> offsets;
    std::set<std::string> ids;
    for (const Json& value : data.items()) {
        if (!value.is_array() || value.size() != 5) return std::nullopt;
        const auto& row = value.items();
        const int64_t offset = row[3].as_int(-1);
        if (!IsHex(row[0].as_string(), 32) || !IsHex(row[1].as_string(), 64) ||
            !PublishedId(row[2].as_string()) || offset < 0 || offset >= int64_t(kSaveFileSize) ||
            !offsets.insert(size_t(offset)).second || !ids.insert(row[2].as_string()).second) return std::nullopt;
        rows.push_back({row[0].as_string(), row[1].as_string(), row[2].as_string(), size_t(offset), row[4].as_bool(), false,
                        snapshot["linked"].as_bool()});
    }
    return rows;
}

Json StoreRows(const std::string& digest, const Rows& rows, const Playthroughs& slots = {}, const std::string& file_id = {}) {
    Json data = Json::Array();
    for (const auto& row : rows) {
        Json value = Json::Array();
        value.push(row.native);
        value.push(row.digest);
        value.push(row.id);
        value.push(int64_t(row.offset));
        value.push(row.legacy);
        data.push(std::move(value));
    }
    Json snapshot = Json::Object();
    snapshot.set("digest", digest);
    snapshot.set("file", file_id);
    snapshot.set("rows", std::move(data));
    snapshot.set("linked", true);
    if (std::ranges::all_of(slots, [](const Playthrough& slot) { return slot.companions.empty() && slot.created == 0; })) return snapshot;
    Json stored = Json::Array();
    for (const Playthrough& slot : slots) {
        Json companions = Json::Object();
        for (const auto& [key, who] : slot.companions) companions.set(key, who);
        Json value = Json::Object();
        value.set("created", slot.created);
        value.set("companions", std::move(companions));
        stored.push(std::move(value));
    }
    snapshot.set("slots", std::move(stored));
    return snapshot;
}

std::optional<CopyMap> ReadCopies(const Json& stored) {
    CopyMap copies;
    if (stored.is_null()) return copies;
    if (!stored.is_object()) return std::nullopt;
    for (const auto& [copy, root] : stored.members()) {
        if (!PublishedId(copy) || !PublishedId(root.as_string()) || stored.has(root.as_string())) return std::nullopt;
        copies.emplace(copy, root.as_string());
    }
    return copies;
}

CopyMap ReadDoubts(const Json& stored) {
    CopyMap doubts;
    for (const auto& [id, before] : stored.members())
        if (PublishedId(id) && PublishedId(before.as_string())) doubts.emplace(id, before.as_string());
    return doubts;
}

Json StoreCopies(const CopyMap& copies) {
    if (copies.empty()) return {};
    Json stored = Json::Object();
    for (const auto& [copy, root] : copies) stored.set(copy, root);
    return stored;
}

std::optional<Json> ReadLedger(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return ec ? std::nullopt : std::optional(Json::Object());
    if (!std::filesystem::is_regular_file(file, ec) || ec) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    auto data = Json::parse(std::string(std::istreambuf_iterator<char>(in), {}));
    if (!data || !data->is_object() || (*data)["version"].as_int() != 1) return std::nullopt;
    for (const auto* key : {"current", "archives", "pending"}) {
        if (!(*data)[key].is_object()) return std::nullopt;
        for (const auto& [name, snapshot] : (*data)[key].members()) {
            if (!ReadRows(snapshot)) return std::nullopt;
        }
    }
    if (!ReadCopies((*data)["copies"])) return std::nullopt;
    return data;
}

bool WriteLedger(const std::filesystem::path& file, Json current, Json archives, Json pending, const CopyMap& copies,
                 const CopyMap& doubts) {
    Json ledger = Json::Object();
    ledger.set("version", 1);
    ledger.set("current", std::move(current));
    ledger.set("archives", std::move(archives));
    ledger.set("pending", std::move(pending));
    if (!copies.empty()) ledger.set("copies", StoreCopies(copies));
    if (!doubts.empty()) ledger.set("doubts", StoreCopies(doubts));
    const auto data = ledger.dump();
    return !WriteSaveAtomically(file, std::span(reinterpret_cast<const uint8_t*>(data.data()), data.size()), nullptr);
}

Rows Observe(const SaveModel& model) {
    Rows rows;
    constexpr size_t kGameRecordStart = 0xD0;
    for (const DataSlotView& slot : model.slots()) {
        for (const CharacterView& character : slot.characters) {
            if (!character.present) continue;
            auto bytes = model.bytes().subspan(character.record_offset + kCharIdentity, kCharIdentityBytes);
            auto native = IdentityOf(std::span<const uint8_t, kCharIdentityBytes>(bytes), int(character.klass));
            if (!native) continue;
            const auto record = model.bytes().subspan(character.record_offset + kGameRecordStart, kCharacterStride);
            std::array<uint8_t, kCharacterStride> comparable{};
            std::ranges::copy(record, comparable.begin());
            const auto ignore = [&](size_t offset, size_t count) {
                std::fill_n(comparable.begin() + (offset - kGameRecordStart), count, uint8_t(0));
            };
            ignore(kCharHpCurrent, kCharClass - kCharHpCurrent);
            ignore(kCharColor, 1);
            ignore(kCharIdentity + 6, 2);
            ignore(kCharName, kCharNameBytes);
            ignore(kCharNameSecond, kCharNameBytes);
            ignore(kCharDifficulty, 1);
            const auto name = model.bytes().subspan(character.record_offset + kCharName, kCharNameBytes);
            rows.push_back({*native, DigestOf(comparable), {}, character.record_offset, false,
                            BornElsewhere(model, character.record_offset), false, std::string(name.begin(), name.end()),
                            BirthSlotOf(model, character.record_offset)});
        }
    }
    return rows;
}

bool ShareRecord(const Rows& a, size_t slot_a, const Rows& b, size_t slot_b) {
    return std::ranges::any_of(a, [&](const LineageRow& x) {
        return DataSlotOf(x.offset) == slot_a && std::ranges::any_of(b, [&](const LineageRow& y) {
            return DataSlotOf(y.offset) == slot_b && x.native == y.native && x.digest == y.digest;
        });
    });
}

// The character `row` is, or nothing. Saving to another DATA slot copies the whole slot, so the proof is the same
// playthrough, an identical record, the same identity in its own slot before, another identical character in the two
// slots, or an identity created in another slot. Two candidates are never chosen between, and a character of another
// playthrough is never one.
std::string CopiedFrom(const Rows& rows, const LineageRow& row, const std::set<size_t>& placed, const Rows& previous,
                       const CopyMap& copies, const Evidence& evidence) {
    std::set<std::string> same_playthrough, same_record, same_slot, same_game, same_identity, others;
    // Two DATA slots of one playthrough, each played on, can number a character of their own alike: another name on another
    // record is another character, unless the identity says the row was created in that very DATA slot of the same playthrough.
    const auto created_there = [&](const LineageRow& other) {
        return row.born_elsewhere && row.birth_slot == DataSlotOf(other.offset) &&
               evidence.now[DataSlotOf(row.offset)][DataSlotOf(other.offset)] == Continuity::kSame;
    };
    for (const LineageRow& other : rows)
        if (placed.contains(other.offset) && other.native == row.native && other.digest != row.digest && !row.name.empty() &&
            !other.name.empty() && other.name != row.name && !created_there(other)) others.insert(RootOf(copies, other.id));
    // A copy renamed since it was made is still the character: one of its records with this name or this content, or the
    // one `row` was created as, says so.
    for (const LineageRow& other : rows)
        if (placed.contains(other.offset) && other.native == row.native &&
            (other.digest == row.digest || other.name == row.name || created_there(other))) others.erase(RootOf(copies, other.id));
    const auto possible = [&](const LineageRow& other, bool earlier) {
        const Continuity relation =
            (earlier ? evidence.before : evidence.now)[DataSlotOf(row.offset)][DataSlotOf(other.offset)];
        if (other.native != row.native || relation == Continuity::kDifferent || others.contains(RootOf(copies, other.id))) return false;
        if (earlier && evidence.proven_only && relation != Continuity::kSame) return false;
        if (relation == Continuity::kSame) same_playthrough.insert(RootOf(copies, other.id));
        return true;
    };
    const auto consider = [&](const Rows& group, const LineageRow& other) {
        const std::string root = RootOf(copies, other.id);
        same_identity.insert(root);
        if (other.digest == row.digest) same_record.insert(root);
        if (ShareRecord(rows, DataSlotOf(row.offset), group, DataSlotOf(other.offset))) same_game.insert(root);
    };
    for (const LineageRow& other : rows)
        if (placed.contains(other.offset) && DataSlotOf(other.offset) != DataSlotOf(row.offset) && possible(other, false))
            consider(rows, other);
    for (const LineageRow& other : previous) {
        if (!possible(other, true)) continue;
        consider(previous, other);
        if (DataSlotOf(other.offset) == DataSlotOf(row.offset)) same_slot.insert(RootOf(copies, other.id));
    }
    if (same_playthrough.size() == 1) return *same_playthrough.begin();
    for (const auto* roots : {&same_record, &same_slot, &same_game})
        if (!roots->empty()) return roots->size() == 1 ? *roots->begin() : std::string();
    return row.born_elsewhere && same_identity.size() == 1 ? *same_identity.begin() : std::string();
}

// Originals first, so a copy finds the character it came from.
std::vector<size_t> CopyOrder(const Rows& rows) {
    std::vector<size_t> order(rows.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::ranges::stable_sort(order, {}, [&](size_t i) { return std::pair(rows[i].born_elsewhere, rows[i].offset); });
    return order;
}

// Ids given before copies were linked: the copies of one character join it, keeping their own ids and marks.
void LinkStored(Rows& rows, const SaveModel& model, const Json& source, CopyMap& copies, const Evidence& evidence) {
    if (source.is_null() || source["linked"].as_bool()) return;
    for (LineageRow& row : rows) row.born_elsewhere = BornElsewhere(model, row.offset);
    std::set<size_t> placed;
    for (const size_t i : CopyOrder(rows)) {
        const std::string root = CopiedFrom(rows, rows[i], placed, {}, copies, evidence);
        if (!root.empty()) LinkCopy(copies, rows[i].id, root);
        placed.insert(rows[i].offset);
    }
}

// A character has at most one record per DATA slot, so these few ids always have a free one and saving over the same
// slots again never adds ids.
std::string CopyId(const Rows& rows, const std::string& root, size_t data_slot) {
    const auto id_of = [&](size_t slot) {
        const std::string key = root + ':' + std::to_string(slot);
        const net::Digest digest = net::sha256(key.data(), key.size());
        return "l" + net::hex_encode(digest.data(), digest.size()).substr(0, 32);
    };
    std::vector<std::string> ids{id_of(data_slot), root};
    for (size_t slot = 0; slot < kDataSlotCount; ++slot) ids.push_back(id_of(slot));
    for (const std::string& id : ids)
        if (std::ranges::find(rows, id, &LineageRow::id) == rows.end()) return id;
    return NewId();
}

bool Extend(Rows& rows, const Rows& previous, CopyMap& copies, CopyMap& doubts, const Evidence& evidence,
            bool first_observation = false) {
    std::set<std::string> used;
    const auto match = [&](auto same_record) {
        const auto same = [&](const LineageRow& row, const LineageRow& old) {
            const Continuity relation = evidence.before[DataSlotOf(row.offset)][DataSlotOf(old.offset)];
            return (evidence.proven_only ? relation == Continuity::kSame : relation != Continuity::kDifferent) && same_record(row, old);
        };
        for (auto& row : rows) {
            if (!row.id.empty()) continue;
            const auto candidate = [&](const LineageRow& old) {
                return old.native == row.native && same(row, old) && !used.contains(old.id);
            };
            if (std::ranges::count_if(previous, candidate) != 1) continue;
            const auto& old = *std::ranges::find_if(previous, candidate);
            if (std::ranges::count_if(rows, [&](const LineageRow& current) {
                    return current.id.empty() && old.native == current.native && same(current, old);
                }) != 1) continue;
            row.id = old.id;
            row.legacy = old.legacy;
            used.insert(old.id);
        }
    };
    match([](const LineageRow& a, const LineageRow& b) { return a.digest == b.digest; });
    const auto count = [](const Rows& group, const std::string& native) {
        return std::ranges::count(group, native, &LineageRow::native);
    };
    match([&](const LineageRow& a, const LineageRow&) {
        return count(rows, a.native) == 1 && count(previous, a.native) == 1;
    });
    // The game's identity can repeat in another DATA slot (a copied slot): within its own DATA slot it still names one
    // character.
    const auto data_slot = [](const LineageRow& row) { return DataSlotOf(row.offset); };
    match([&](const LineageRow& a, const LineageRow& b) {
        if (data_slot(a) != data_slot(b)) return false;
        // Another character of the save with this very record was saved over the slot.
        const bool replaced = b.linked && a.digest != b.digest && std::ranges::any_of(previous, [&](const LineageRow& other) {
            return other.native == a.native && other.digest == a.digest && RootOf(copies, other.id) != RootOf(copies, b.id);
        });
        if (replaced) return false;
        const auto unpaired_new = [&](const LineageRow& row) {
            return row.native == a.native && data_slot(row) == data_slot(a) && row.id.empty();
        };
        const auto unpaired_old = [&](const LineageRow& row) {
            return row.native == a.native && data_slot(row) == data_slot(a) && !used.contains(row.id);
        };
        return std::ranges::count_if(rows, unpaired_new) == 1 && std::ranges::count_if(previous, unpaired_old) == 1;
    });
    std::set<size_t> placed;
    for (const auto& row : rows)
        if (!row.id.empty()) placed.insert(row.offset);
    for (const size_t i : CopyOrder(rows)) {
        LineageRow& row = rows[i];
        if (!row.id.empty()) continue;
        const std::string root = CopiedFrom(rows, row, placed, previous, copies, evidence);
        std::string id = root.empty() ? NewId() : CopyId(rows, root, data_slot(row));
        if (id.empty()) return false;
        if (root.empty() && evidence.doubtful[data_slot(row)]) {
            const auto before = std::ranges::find_if(previous, [&](const LineageRow& old) {
                return old.native == row.native && data_slot(old) == data_slot(row);
            });
            if (before != previous.end()) doubts[id] = RootOf(copies, before->id);
        }
        row.id = std::move(id);
        if (root.empty()) row.legacy = first_observation && count(rows, row.native) == 1;
        else LinkCopy(copies, row.id, root);
        placed.insert(row.offset);
    }
    return true;
}

const Json* CopyOf(const Json& snapshots, const std::string& digest, const Json* copy, bool& ambiguous) {
    for (const auto& [key, candidate] : snapshots.members()) {
        if (candidate["digest"].as_string() != digest) continue;
        if (copy) {
            const auto a = ReadRows(*copy), b = ReadRows(candidate);
            if (!a || !b || !std::ranges::equal(*a, *b, [](const LineageRow& x, const LineageRow& y) {
                    return x.id == y.id && x.offset == y.offset;
                })) {
                ambiguous = true;
                return nullptr;
            }
            continue;
        }
        copy = &candidate;
    }
    return copy;
}

} // namespace

bool PublishedId(std::string_view id) {
    return id.size() == 33 && id.front() == 'l' && IsHex(id.substr(1), 32);
}

CharacterIds::CharacterIds(const std::filesystem::path& user_dir, std::span<const DiscoveredSave> saves) {
    const auto file = user_dir / "character_lineage.json";
    const auto read = [&] {
        const auto ledger = user_dir.empty() ? std::optional(Json::Object()) : ReadLedger(file);
        if (!ledger) return false;
        if (!user_dir.empty() && !ledger->has("version") && !KeepMarksOfLostLineage(user_dir)) return false;
        copies_ = ReadCopies((*ledger)["copies"]).value_or(CopyMap{});
        doubts_ = ReadDoubts((*ledger)["doubts"]);
        Json current = Json::Object(), pending = Json::Object();
        const Json& previous = (*ledger)["current"];
        const Json& archives = (*ledger)["archives"];
        const Json& waiting = (*ledger)["pending"];
        for (const auto& save : saves) {
            if (!ProTitleInfo(save.title_id)) continue;
            const std::string origin = Origin(save);
            const Json& old = previous[origin];
            const Json& next = waiting[origin];
            if (!ValidSave(save)) {
                if (!old.is_null()) current.set(origin, old);
                if (!next.is_null()) pending.set(origin, next);
                continue;
            }
            const std::string digest = DigestOf(save.model.bytes());
            const std::string file_id = FileIdentity(save.save0_path);
            const bool continuous = old["file"].as_string() == file_id;
            Evidence evidence = EvidenceOf(save.model, old, !continuous);
            const auto keep_slots = [&](const Json& snapshot) {
                if (snapshot.has("slots")) evidence.slots = ReadPlaythroughs(snapshot);
            };
            if (!file_id.empty() && !user_dir.empty()) {
                std::error_code ec;
                if (std::filesystem::last_write_time(save.save0_path, ec) != save.modified || ec) return false;
            }
            Rows rows;
            if (next["digest"].as_string() == digest) {
                rows = *ReadRows(next);
                LinkStored(rows, save.model, next, copies_, evidence);
                keep_slots(next);
            } else {
                if (!next.is_null()) pending.set(origin, next);
                const Json* copy = old["digest"].as_string() == digest ? &old : nullptr;
                if (!copy && (old.is_null() || !continuous)) {
                    bool ambiguous = false;
                    copy = CopyOf(previous, digest, nullptr, ambiguous);
                    if (!ambiguous) copy = CopyOf(current, digest, copy, ambiguous);
                }
                if (!copy && std::ranges::find(evidence.doubtful, true) != evidence.doubtful.end() &&
                    archives[digest]["origin"].as_string() == origin) copy = &archives[digest];
                if (copy) {
                    rows = *ReadRows(*copy);
                    if (copy != &old && !previous.is_null()) for (auto& row : rows) row.legacy = false;
                    LinkStored(rows, save.model, *copy, copies_, evidence);
                    keep_slots(*copy);
                } else {
                    rows = Observe(save.model);
                    if (!Extend(rows, old.is_null() ? Rows{} : ReadRows(old).value_or(Rows{}), copies_, doubts_, evidence,
                                old.is_null())) return false;
                    LinkStored(rows, save.model, old, copies_, evidence);
                }
            }
            current.set(origin, StoreRows(digest, rows, evidence.slots, file_id));
            for (size_t slot = 0; slot < kDataSlotCount; ++slot)
                for (size_t other = 0; other < kDataSlotCount; ++other)
                    if (evidence.now[slot][other] == Continuity::kDifferent) independent_.emplace(origin, slot, other);
            for (const auto& row : rows)
                entries_.push_back({origin, save.title_id, save.dir_name, row.native, row.id, row.offset, row.legacy});
            const auto name_at = [&](size_t offset) { return save.model.bytes().subspan(offset + kCharName, kCharNameBytes); };
            for (const auto& a : rows)
                for (const auto& b : rows)
                    if (a.native == b.native && RootOf(copies_, a.id) != RootOf(copies_, b.id) &&
                        evidence.now[DataSlotOf(a.offset)][DataSlotOf(b.offset)] == Continuity::kSame &&
                        !std::ranges::equal(name_at(a.offset), name_at(b.offset))) apart_.emplace(origin, a.offset, b.offset);
            Container container{origin, save.title_id, save.dir_name, {evidence.slots.begin(), evidence.slots.end()}, {}};
            for (size_t slot = 0; slot < kDataSlotCount; ++slot)
                container.clocks.emplace_back(U32At(save.model.bytes(), save.model.slots()[slot].base_offset + kDataSlotCreatedOffset),
                                              PlayTimeOf(save.model, slot));
            containers_.push_back(std::move(container));
        }
        for (const auto& [origin, old] : previous.members()) {
            if (current.has(origin)) continue;
            if (!user_dir.empty() && !origin.starts_with('/')) {
                std::error_code ec;
                const auto path = user_dir / kSavedataFolder / origin / "SAVE0.DAT";
                if (std::filesystem::exists(path, ec) || ec) return false;
            }
            current.set(origin, StoreRows(std::string(64, '0'), {}));
        }
        return user_dir.empty() || (current.dump() == previous.dump() && pending.dump() == waiting.dump() &&
                                    StoreCopies(copies_).dump() == (*ledger)["copies"].dump() &&
                                    StoreCopies(doubts_).dump() == (*ledger)["doubts"].dump()) ||
               WriteLedger(file, std::move(current), archives.is_object() ? archives : Json::Object(), std::move(pending), copies_,
                           doubts_);
    };
    if (user_dir.empty()) ready_ = read();
    else ready_ = WithCharacterFileLock(file, read);
    if (!ready_) entries_.clear(), containers_.clear(), copies_.clear(), doubts_.clear(), independent_.clear(), apart_.clear();
}

std::filesystem::path UserRootOfSave(const std::filesystem::path& save0) {
    const auto savedata = save0.parent_path().parent_path().parent_path().parent_path();
    return savedata.filename() == kSavedataFolder ? savedata.parent_path() : std::filesystem::path{};
}

bool PrepareReplacement(const std::filesystem::path& user_dir, const DiscoveredSave& before, std::span<const uint8_t> after,
                        bool continuation) {
    if (user_dir.empty()) return false;
    const auto file = user_dir / "character_lineage.json";
    const SaveModel model = SaveModel::FromBytes(after);
    if (!model.valid()) return false;
    return WithCharacterFileLock(file, [&] {
        const auto ledger = ReadLedger(file);
        if (!ledger || (!ledger->has("version") && !KeepMarksOfLostLineage(user_dir))) return false;
        const std::string origin = Origin(before), digest = DigestOf(after);
        Json current = (*ledger)["current"], archives = (*ledger)["archives"], pending = (*ledger)["pending"];
        if (!current.is_object()) current = Json::Object();
        if (!archives.is_object()) archives = Json::Object();
        if (!pending.is_object()) pending = Json::Object();
        CopyMap copies = ReadCopies((*ledger)["copies"]).value_or(CopyMap{}), doubts = ReadDoubts((*ledger)["doubts"]);
        if (ValidSave(before)) {
            const std::string old_digest = DigestOf(before.model.bytes());
            const std::string file_id = FileIdentity(before.save0_path);
            Rows rows = Observe(before.model);
            const auto& known = current[origin];
            const auto& staged = pending[origin];
            if (staged["digest"].as_string() == old_digest) rows = *ReadRows(staged);
            else if (known["digest"].as_string() == old_digest) rows = *ReadRows(known);
            const Json& source = staged["digest"].as_string() == old_digest ? staged : known;
            const Evidence evidence = EvidenceOf(before.model, source, known["file"].as_string() != file_id);
            if (staged["digest"].as_string() != old_digest && known["digest"].as_string() != old_digest &&
                !Extend(rows, known.is_null() ? Rows{} : ReadRows(known).value_or(Rows{}), copies, doubts, evidence, known.is_null()))
                return false;
            LinkStored(rows, before.model, source, copies, evidence);
            current.set(origin, StoreRows(old_digest, rows, evidence.slots, file_id));
            if (!archives.has(old_digest)) {
                Json archived = StoreRows(old_digest, rows, evidence.slots);
                archived.set("origin", origin);
                archives.set(old_digest, std::move(archived));
            }
        }
        bool ambiguous = false;
        const Json* copy = continuation ? nullptr : CopyOf(current, digest, archives.has(digest) ? &archives[digest] : nullptr,
                                                          ambiguous);
        Rows rows = copy ? *ReadRows(*copy) : Observe(model);
        if (copy && (*copy)["origin"].as_string() != origin && copy != &current[origin]) {
            for (auto& row : rows) row.legacy = false;
        }
        const Evidence evidence = EvidenceOf(model, copy ? *copy : current[origin], !continuation);
        if (copy) LinkStored(rows, model, *copy, copies, evidence);
        else if (!Extend(rows, current.has(origin) ? ReadRows(current[origin]).value_or(Rows{}) : Rows{}, copies, doubts, evidence))
            return false;
        if (current[origin]["digest"].as_string() != digest) pending.set(origin, StoreRows(digest, rows, evidence.slots));
        return WriteLedger(file, std::move(current), std::move(archives), std::move(pending), copies, doubts);
    });
}

std::string CharacterIds::Published(const DiscoveredSave& save, const CharacterView& character) const {
    const std::string origin = Origin(save);
    for (const auto& entry : entries_) {
        if (entry.origin == origin && entry.offset == character.record_offset) return entry.id;
    }
    return {};
}

std::string CharacterIds::Canonical(const DiscoveredSave& save, const CharacterView& character) const {
    return CanonicalOf(Published(save, character));
}

std::string CharacterIds::CanonicalOf(std::string_view id) const { return RootOf(copies_, id); }

std::vector<std::string> CharacterIds::Copies(std::string_view canonical) const {
    std::vector<std::string> ids{std::string(canonical)};
    for (const auto& [copy, root] : copies_)
        if (root == canonical) ids.push_back(copy);
    return ids;
}

bool CharacterIds::PermitsLegacy(const DiscoveredSave& save, const CharacterView& character) const {
    const std::string origin = Origin(save);
    return std::ranges::any_of(entries_, [&](const Entry& entry) {
        return entry.origin == origin && entry.offset == character.record_offset && entry.legacy;
    });
}

std::string CharacterIds::Resolve(std::string_view title, std::string_view directory, std::string_view native,
                                  bool* ambiguous) const {
    if (ambiguous) *ambiguous = false;
    std::string id;
    for (const auto& entry : entries_) {
        if (entry.title_id != title || entry.save_dir != directory || (entry.native != native && entry.id != native)) continue;
        if (!id.empty() && id != entry.id) {
            if (ambiguous) *ambiguous = true;
            return {};
        }
        id = entry.id;
    }
    return id;
}

std::string CharacterIds::ResolveCanonical(std::string_view title, std::string_view directory, std::string_view native,
                                           bool* ambiguous) const {
    if (ambiguous) *ambiguous = false;
    const std::string wanted = RootOf(copies_, native);
    std::string id;
    for (const auto& entry : entries_) {
        const std::string canonical = RootOf(copies_, entry.id);
        if (entry.title_id != title || entry.save_dir != directory || (entry.native != native && canonical != wanted)) continue;
        if (!id.empty() && id != canonical) {
            if (ambiguous) *ambiguous = true;
            return {};
        }
        id = canonical;
    }
    return id;
}

std::vector<std::string> CharacterIds::Candidates(std::string_view title, std::string_view directory,
                                                  std::string_view native) const {
    std::vector<std::string> ids;
    for (const auto& entry : entries_) {
        if (entry.title_id != title || entry.save_dir != directory || entry.native != native) continue;
        std::string canonical = RootOf(copies_, entry.id);
        if (std::ranges::find(ids, canonical) == ids.end()) ids.push_back(std::move(canonical));
    }
    return ids;
}

bool CharacterIds::Independent(const DiscoveredSave& save, std::string_view a, std::string_view b) const {
    const std::string origin = Origin(save);
    bool compared = false;
    for (const Entry& x : entries_) {
        if (x.origin != origin || RootOf(copies_, x.id) != a) continue;
        for (const Entry& y : entries_) {
            if (y.origin != origin || RootOf(copies_, y.id) != b) continue;
            if (!independent_.contains({origin, DataSlotOf(x.offset), DataSlotOf(y.offset)}) &&
                !apart_.contains({origin, x.offset, y.offset})) return false;
            compared = true;
        }
    }
    return compared;
}

Continuity CharacterIds::Relate(const Campaign& campaign, const Container& container, size_t slot) const {
    const auto here = [&](const Entry& entry) { return entry.origin == container.origin && DataSlotOf(entry.offset) == slot; };
    if (std::ranges::none_of(entries_, here)) return Continuity::kDifferent;
    const Playthrough& saved = container.slots[slot];
    const Continuity relation = Compare(campaign.playthrough, saved);
    if (relation != Continuity::kUnknown) return relation;
    if (Restarted(saved, campaign.playthrough)) return Continuity::kDifferent;
    // A New Game always has its 28 companions: without them the campaign was loaded from the slot it saves to.
    const bool loaded = campaign.playthrough.companions.size() < size_t(kPlaythroughProof) && int(slot) == campaign.data_slot &&
                        std::ranges::any_of(entries_, [&](const Entry& entry) {
                            return here(entry) && campaign.players.contains(entry.native);
                        });
    return loaded ? Continuity::kSame : Continuity::kUnknown;
}

Located CharacterIds::Locate(std::string_view title, std::string_view directory, const Campaign& campaign,
                             std::string_view native, bool saved_since) const {
    using Places = std::vector<std::pair<const Container*, size_t>>;
    Places own, copies, unknown;
    for (const Container& container : containers_) {
        if (container.title_id != title || container.save_dir != directory) continue;
        for (size_t slot = 0; slot < container.slots.size(); ++slot) {
            if (saved_since && container.clocks[slot].second < campaign.play_time) continue;
            const Continuity relation = Relate(campaign, container, slot);
            const bool rewritten = !saved_since || slot >= campaign.saved.size() || campaign.saved[slot] != container.clocks[slot];
            if (relation == Continuity::kSame)
                (campaign.data_slot < 0 || campaign.data_slot == int(slot) ? own : copies).emplace_back(&container, slot);
            else if (relation == Continuity::kUnknown && rewritten) unknown.emplace_back(&container, slot);
        }
    }
    Located found;
    const auto collect = [&](const Places& places) {
        for (const auto& [container, slot] : places) {
            for (const Entry& entry : entries_) {
                if (entry.origin != container->origin || DataSlotOf(entry.offset) != slot) continue;
                if (!native.empty() && entry.native != native) continue;
                std::string id = RootOf(copies_, entry.id);
                if (std::ranges::find(found.characters, id) == found.characters.end()) found.characters.push_back(std::move(id));
            }
        }
        return !found.characters.empty();
    };
    if (!own.empty() || !copies.empty()) {
        found.campaign = Continuity::kSame;
        found.own = collect(own);
        if (!found.own && collect(copies)) found.own = own.empty();
    } else if (!unknown.empty()) {
        found.campaign = Continuity::kUnknown;
        collect(unknown);
    }
    return found;
}

void CharacterIds::NoteSaved(std::string_view title, std::string_view directory, Campaign& campaign) const {
    const auto container = std::ranges::find_if(containers_, [&](const Container& c) {
        return c.title_id == title && c.save_dir == directory;
    });
    if (container != containers_.end()) campaign.saved = container->clocks;
}

std::string CharacterIds::MayBe(std::string_view canonical) const {
    for (const std::string& id : Copies(canonical))
        if (const auto it = doubts_.find(id); it != doubts_.end()) return RootOf(copies_, it->second);
    return {};
}

std::optional<Campaign> CampaignOf(std::span<const uint8_t> play_data, int data_slot) {
    if (play_data.size() < kLivePlayDataSize) return std::nullopt;
    Campaign campaign;
    campaign.data_slot = data_slot >= 0 && data_slot < int(kDataSlotCount) ? data_slot : -1;
    campaign.play_time = U32At(play_data, kDataSlotPlayTimeOffset - size_t(kLiveHeader));
    campaign.playthrough = PlaythroughAt(play_data, -kLiveHeader);
    for (size_t i = 0; i < kCharacterCount; ++i) {
        const size_t record = kCharacterOffset + i * kCharacterStride - size_t(kLiveHeader);
        const auto identity = play_data.subspan(record + kCharIdentity, kCharIdentityBytes);
        if (auto native = IdentityOf(std::span<const uint8_t, kCharIdentityBytes>(identity), play_data[record + kCharClass]))
            campaign.players.insert(std::move(*native));
    }
    if (campaign.playthrough.companions.empty() && campaign.players.empty()) return std::nullopt;
    return campaign;
}

Json StoreCampaign(const Campaign& campaign) {
    Json companions = Json::Object(), players = Json::Array(), saved = Json::Array();
    for (const auto& [key, who] : campaign.playthrough.companions) companions.set(key, who);
    for (const std::string& native : campaign.players) players.push(native);
    for (const auto& [created, seconds] : campaign.saved) {
        Json clock = Json::Array();
        clock.push(created);
        clock.push(seconds);
        saved.push(std::move(clock));
    }
    Json stored = Json::Object();
    stored.set("generation", campaign.generation);
    stored.set("slot", campaign.data_slot);
    stored.set("time", campaign.play_time);
    stored.set("created", campaign.playthrough.created);
    stored.set("companions", std::move(companions));
    stored.set("players", std::move(players));
    stored.set("saved", std::move(saved));
    return stored;
}

Campaign ReadCampaign(const Json& stored) {
    Campaign campaign;
    campaign.generation = stored["generation"].as_string();
    campaign.data_slot = int(stored["slot"].as_int(-1));
    campaign.play_time = uint32_t(stored["time"].as_int());
    campaign.playthrough.created = uint32_t(stored["created"].as_int());
    for (const auto& [key, who] : stored["companions"].members())
        if (IsHex(key, 16) && IsHex(who.as_string(), 12)) campaign.playthrough.companions.emplace(key, who.as_string());
    for (const Json& native : stored["players"].items()) campaign.players.insert(native.as_string());
    for (const Json& clock : stored["saved"].items()) {
        if (clock.size() != 2) continue;
        campaign.saved.emplace_back(uint32_t(clock.items()[0].as_int()), uint32_t(clock.items()[1].as_int()));
    }
    return campaign;
}

namespace {

constexpr size_t kKnownCampaigns = 8;
constexpr uint32_t kScanSeconds = 10;
std::mutex g_live_lock;
std::optional<Campaign> g_live;
uint32_t g_live_scanned = 0;
std::deque<Campaign> g_known_campaigns;

void KeepLive() {
    const auto known = std::ranges::find(g_known_campaigns, g_live->generation, &Campaign::generation);
    if (known != g_known_campaigns.end()) {
        *known = *g_live;
        return;
    }
    g_known_campaigns.push_back(*g_live);
    if (g_known_campaigns.size() > kKnownCampaigns) g_known_campaigns.pop_front();
}

} // namespace

bool ObserveLiveCampaign(std::span<const uint8_t> play_data, int data_slot) {
    if (play_data.size() < kLivePlayDataSize) return false;
    const uint32_t created = U32At(play_data, kDataSlotCreatedOffset - size_t(kLiveHeader));
    const uint32_t seconds = U32At(play_data, kDataSlotPlayTimeOffset - size_t(kLiveHeader));
    const std::lock_guard guard(g_live_lock);
    if (g_live && created == g_live->playthrough.created && seconds >= g_live->play_time && seconds - g_live_scanned < kScanSeconds) {
        g_live->play_time = seconds;
        if (data_slot >= 0 && data_slot < int(kDataSlotCount)) g_live->data_slot = data_slot;
        return false;
    }
    std::optional<Campaign> now = CampaignOf(play_data, data_slot);
    if (!now) return false;
    const bool continues = g_live && seconds >= g_live->play_time && created >= g_live->playthrough.created &&
                           Compare(now->playthrough, g_live->playthrough) != Continuity::kDifferent;
    if (continues) {
        now->generation = g_live->generation;
        if (now->data_slot < 0) now->data_slot = g_live->data_slot;
        now->playthrough.companions.insert(g_live->playthrough.companions.begin(), g_live->playthrough.companions.end());
    } else {
        std::array<uint8_t, 16> bytes{};
        if (!net::random_bytes(bytes.data(), bytes.size())) {
            g_live.reset();
            return false;
        }
        now->generation = net::hex_encode(bytes.data(), bytes.size());
    }
    g_live = std::move(now);
    g_live_scanned = seconds;
    KeepLive();
    return !continues;
}

void MoveLiveCampaign(int data_slot) {
    const std::lock_guard guard(g_live_lock);
    if (g_live && data_slot >= 0 && data_slot < int(kDataSlotCount)) g_live->data_slot = data_slot;
}

void LeaveLiveCampaign() {
    const std::lock_guard guard(g_live_lock);
    if (g_live) KeepLive();
    g_live.reset();
}

std::optional<Campaign> LiveCampaign() {
    const std::lock_guard guard(g_live_lock);
    return g_live;
}

std::string LiveGeneration() {
    const std::lock_guard guard(g_live_lock);
    return g_live ? g_live->generation : std::string();
}

uint32_t LivePlayTime() {
    const std::lock_guard guard(g_live_lock);
    return g_live ? g_live->play_time : 0;
}

std::optional<Campaign> KnownCampaign(std::string_view generation) {
    const std::lock_guard guard(g_live_lock);
    if (generation.empty()) return std::nullopt;
    if (g_live && g_live->generation == generation) return g_live;
    const auto known = std::ranges::find(g_known_campaigns, generation, &Campaign::generation);
    return known == g_known_campaigns.end() ? std::nullopt : std::optional(*known);
}

RuntimeIdentity ResolveRuntimeIdentity(const std::filesystem::path& user_dir, std::string_view title, std::string_view directory,
                                       std::string_view native) {
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user_dir, "");
    const CharacterIds ids(user_dir, saves);
    RuntimeIdentity identity;
    if (const std::optional<Campaign> campaign = LiveCampaign()) {
        const Located found = ids.Locate(title, directory, *campaign, native);
        if (found.certain()) identity.id = found.characters.front();
        identity.ambiguous = found.campaign == Continuity::kSame && found.own && found.characters.size() > 1;
        return identity;
    }
    identity.id = ids.ResolveCanonical(title, directory, native, &identity.ambiguous);
    return identity;
}

Snapshot SnapshotOf(std::span<const DiscoveredSave> saves, const IntegrityOf& integrity_of, const CharacterIds& ids) {
    std::map<std::string, Character> by_id;
    std::optional<uint32_t> clean_gold, any_gold;
    int any_gold_integrity = -1;
    bool complete = ids.ready();
    for (const DiscoveredSave& save : saves) {
        if (!ProTitleInfo(save.title_id)) continue;
        if (!save.error.empty() || !save.model.valid()) {
            complete = false;
            continue;
        }
        const int integrity = integrity_of(save.title_id, save.dir_name, kSharedScope);
        for (const DataSlotView& slot : save.model.slots()) {
            bool holds = false;
            for (const CharacterView& view : slot.characters) {
                if (!view.present) continue;
                holds = true;
                const auto bytes = save.model.bytes().subspan(view.record_offset + kCharIdentity, kCharIdentityBytes);
                const auto native = IdentityOf(std::span<const uint8_t, kCharIdentityBytes>(bytes), int(view.klass));
                if (!native) continue;
                const std::string id = ids.Canonical(save, view);
                if (id.empty()) { complete = false; continue; }
                Character c{id, view.name, int(view.klass), SaveModel::DisplayedLevel(view.level_stored), view.difficulty,
                            integrity_of(save.title_id, save.dir_name, id)};
                if (c.name.empty()) c.name = std::string(ClassName(view.klass));
                const auto [it, added] = by_id.emplace(id, c);
                if (added) continue;
                // Copies of one character (another DATA slot, container or title) share its integrity; the furthest is shown.
                const int integrity = MergeCharacterIntegrity(it->second.integrity, c.integrity);
                if (c.level > it->second.level) it->second = c;
                it->second.integrity = integrity;
            }
            if (!holds) continue;
            if (integrity == 0) clean_gold = std::max(clean_gold.value_or(0), slot.gold);
            if (!any_gold || slot.gold > *any_gold) {
                any_gold = slot.gold;
                any_gold_integrity = integrity;
            }
        }
    }
    Snapshot out;
    out.complete = complete;
    out.copies = ids.CopiesMap();
    for (auto& [id, c] : by_id) out.characters.push_back(std::move(c));
    std::stable_sort(out.characters.begin(), out.characters.end(), [](const Character& a, const Character& b) {
        return a.level != b.level ? a.level > b.level : a.id < b.id;
    });
    if (out.characters.size() > kMaxCharacters) out.characters.resize(kMaxCharacters);
    if (clean_gold) {
        out.gold = std::min(*clean_gold, kMaxGold);
        out.gold_integrity = 0;
    } else if (any_gold) {
        out.gold = std::min(*any_gold, kMaxGold);
        out.gold_integrity = any_gold_integrity;
    }
    return out;
}

Snapshot ReadSnapshot(const std::filesystem::path& user_dir) {
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user_dir, "");
    CharacterIntegrityReader reader(user_dir, saves);
    std::map<std::string, IntegrityUnknown, std::less<>> unknown;
    auto snapshot = SnapshotOf(saves, [&](std::string_view title_id, std::string_view save_dir, std::string_view scope) {
        const SaveKey key{std::string(title_id), std::string(save_dir)};
        if (scope == kSharedScope) return reader.Scope(key, scope);
        IntegrityUnknown why = IntegrityUnknown::kNone;
        const int integrity = reader.Character(key, scope, &why);
        if (integrity < 0) unknown.try_emplace(std::string(scope), why);
        return integrity;
    }, reader.Ids());
    if (!snapshot.complete) {
        std::puts(reader.Ids().ready() ? "Leaderboards: incomplete save scan; character sync deferred"
                                       : "Leaderboards: character lineage unavailable; character sync deferred");
        return snapshot;
    }
    std::vector<IntegrityUnknown> reasons;
    for (Character& c : snapshot.characters) {
        const auto it = unknown.find(c.id);
        c.unknown = it == unknown.end() ? IntegrityUnknown::kNone : it->second;
        reasons.push_back(c.unknown);
    }
    // Logged when it changes: the periodic sync reads the saves again after every game save.
    static std::mutex logged_lock;
    static std::string logged;
    const std::string line = DescribeCharacterIntegrity(snapshot.characters, reasons, reader.StoreErrors());
    const std::lock_guard guard(logged_lock);
    if (line != logged) {
        std::printf("%s\n", line.c_str());
        logged = line;
    }
    return snapshot;
}

net::Json BodyOf(const Snapshot& snapshot) {
    net::Json characters = net::Json::Array();
    for (const Character& c : snapshot.characters) {
        const char* klass = ClassWire(c.klass);
        if (!klass) continue;
        net::Json item = net::Json::Object();
        item.set("id", c.id);
        item.set("name", c.name);
        item.set("class", klass);
        item.set("level", c.level);
        if (const char* difficulty = DifficultyWire(c.difficulty)) item.set("difficulty", difficulty);
        if (c.integrity >= 0) item.set("integrity", c.integrity);
        characters.push(std::move(item));
    }
    net::Json body = net::Json::Object();
    body.set("format", kFormat);
    body.set("characters", std::move(characters));
    if (snapshot.gold) {
        net::Json gold = net::Json::Object();
        gold.set("amount", int64_t(*snapshot.gold));
        if (snapshot.gold_integrity >= 0) gold.set("integrity", snapshot.gold_integrity);
        body.set("gold", std::move(gold));
    }
    return body;
}

std::string Signature(const net::Json& body) {
    const std::string text = body.dump();
    const net::Digest digest = net::sha256(text.data(), text.size());
    return net::hex_encode(digest.data(), digest.size());
}

std::string ReadSent(const std::filesystem::path& user_dir, const std::string& account) {
    std::ifstream in(user_dir / kSentFile);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string who, signature;
        if (fields >> who >> signature && who == account) return signature;
    }
    return {};
}

bool WriteSent(const std::filesystem::path& user_dir, const std::string& account, const std::string& signature) {
    if (account.empty() || signature.empty()) return false;
    std::ofstream out(user_dir / kSentFile, std::ios::binary | std::ios::trunc);
    out << account << ' ' << signature << '\n';
    return bool(out);
}

std::string SavesStamp(const std::filesystem::path& user_dir) {
    std::error_code error;
    std::vector<std::string> parts;
    const auto add = [&](const std::filesystem::path& file) {
        std::error_code e;
        const auto size = std::filesystem::file_size(file, e);
        const auto ticks =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::filesystem::last_write_time(file, e).time_since_epoch());
        parts.push_back(file.generic_string() + ' ' + std::to_string(size) + ' ' + std::to_string(int64_t(ticks.count())));
    };
    const std::filesystem::path root = user_dir / std::string(kSavedataFolder);
    for (auto it = std::filesystem::recursive_directory_iterator(root, error); !error && it != std::filesystem::end(it);
         it.increment(error)) {
        if (it->path().filename() == "SAVE0.DAT") add(it->path());
    }
    if (std::error_code e; std::filesystem::exists(CharacterIntegrityStorePath(user_dir), e))
        add(CharacterIntegrityStorePath(user_dir));
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (const std::string& part : parts) out += part + '\n';
    return out;
}

} // namespace dcp::character_sync
