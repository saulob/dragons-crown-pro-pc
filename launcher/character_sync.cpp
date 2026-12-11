#include "character_sync.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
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
    size_t offset;
    bool legacy = false;
};
using Rows = std::vector<LineageRow>;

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

bool ValidSave(const DiscoveredSave& save) {
    return ProTitleInfo(save.title_id) && save.error.empty() && save.model.valid();
}

bool IsHex(std::string_view value, size_t size) {
    return value.size() == size && std::ranges::all_of(value, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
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
        rows.push_back({row[0].as_string(), row[1].as_string(), row[2].as_string(), size_t(offset), row[4].as_bool()});
    }
    return rows;
}

Json StoreRows(const std::string& digest, const Rows& rows, const std::string& file_id = {}) {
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
    return snapshot;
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
    return data;
}

bool WriteLedger(const std::filesystem::path& file, Json current, Json archives, Json pending) {
    Json ledger = Json::Object();
    ledger.set("version", 1);
    ledger.set("current", std::move(current));
    ledger.set("archives", std::move(archives));
    ledger.set("pending", std::move(pending));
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
            rows.push_back({*native, DigestOf(comparable), {}, character.record_offset});
        }
    }
    return rows;
}

bool Extend(Rows& rows, const Rows& previous, bool first_observation = false) {
    std::set<std::string> used;
    const auto match = [&](auto same) {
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
    const auto data_slot = [](const LineageRow& row) { return row.offset / kDataSlotStride; };
    match([&](const LineageRow& a, const LineageRow& b) {
        if (data_slot(a) != data_slot(b)) return false;
        const auto unpaired_new = [&](const LineageRow& row) {
            return row.native == a.native && data_slot(row) == data_slot(a) && row.id.empty();
        };
        const auto unpaired_old = [&](const LineageRow& row) {
            return row.native == a.native && data_slot(row) == data_slot(a) && !used.contains(row.id);
        };
        return std::ranges::count_if(rows, unpaired_new) == 1 && std::ranges::count_if(previous, unpaired_old) == 1;
    });
    for (auto& row : rows) {
        if (row.id.empty()) {
            row.id = NewId();
            row.legacy = first_observation && count(rows, row.native) == 1;
        }
        if (row.id.empty()) return false;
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
            if (!file_id.empty() && !user_dir.empty()) {
                std::error_code ec;
                if (std::filesystem::last_write_time(save.save0_path, ec) != save.modified || ec) return false;
            }
            Rows rows;
            if (next["digest"].as_string() == digest) {
                rows = *ReadRows(next);
            } else {
                if (!next.is_null()) pending.set(origin, next);
                const Json* copy = old["digest"].as_string() == digest ? &old : nullptr;
                if (!copy && (old.is_null() || old["file"].as_string() != file_id)) {
                    bool ambiguous = false;
                    copy = CopyOf(previous, digest, nullptr, ambiguous);
                    if (!ambiguous) copy = CopyOf(current, digest, copy, ambiguous);
                }
                if (copy) {
                    rows = *ReadRows(*copy);
                    if (copy != &old && !previous.is_null()) for (auto& row : rows) row.legacy = false;
                } else {
                    rows = Observe(save.model);
                    const bool continuous = old["file"].as_string() == file_id;
                    if (!Extend(rows, continuous ? ReadRows(old).value_or(Rows{}) : Rows{}, old.is_null())) return false;
                }
            }
            current.set(origin, StoreRows(digest, rows, file_id));
            for (const auto& row : rows)
                entries_.push_back({origin, save.title_id, save.dir_name, row.native, row.id, row.offset, row.legacy});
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
        return user_dir.empty() || (current.dump() == previous.dump() && pending.dump() == waiting.dump()) ||
               WriteLedger(file, std::move(current), archives.is_object() ? archives : Json::Object(), std::move(pending));
    };
    if (user_dir.empty()) ready_ = read();
    else ready_ = WithCharacterFileLock(file, read);
    if (!ready_) entries_.clear();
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
        if (!ledger) return false;
        const std::string origin = Origin(before), digest = DigestOf(after);
        Json current = (*ledger)["current"], archives = (*ledger)["archives"], pending = (*ledger)["pending"];
        if (!current.is_object()) current = Json::Object();
        if (!archives.is_object()) archives = Json::Object();
        if (!pending.is_object()) pending = Json::Object();
        if (ValidSave(before)) {
            const std::string old_digest = DigestOf(before.model.bytes());
            const std::string file_id = FileIdentity(before.save0_path);
            Rows rows = Observe(before.model);
            const auto& known = current[origin];
            const auto& staged = pending[origin];
            if (staged["digest"].as_string() == old_digest) rows = *ReadRows(staged);
            else if (known["digest"].as_string() == old_digest) rows = *ReadRows(known);
            else if (!Extend(rows, known["file"].as_string() == file_id ? ReadRows(known).value_or(Rows{}) : Rows{},
                             known.is_null())) return false;
            current.set(origin, StoreRows(old_digest, rows, file_id));
            if (!archives.has(old_digest)) {
                Json archived = StoreRows(old_digest, rows);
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
        if (!copy && !Extend(rows, continuation ? ReadRows(current[origin]).value_or(Rows{}) : Rows{})) return false;
        if (current[origin]["digest"].as_string() != digest) pending.set(origin, StoreRows(digest, rows));
        return WriteLedger(file, std::move(current), std::move(archives), std::move(pending));
    });
}

std::string CharacterIds::Published(const DiscoveredSave& save, const CharacterView& character) const {
    const std::string origin = Origin(save);
    for (const auto& entry : entries_) {
        if (entry.origin == origin && entry.offset == character.record_offset) return entry.id;
    }
    return {};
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

std::vector<std::string> CharacterIds::Candidates(std::string_view title, std::string_view directory,
                                                  std::string_view native) const {
    std::vector<std::string> ids;
    for (const auto& entry : entries_) {
        if (entry.title_id != title || entry.save_dir != directory || entry.native != native) continue;
        if (std::ranges::find(ids, entry.id) == ids.end()) ids.push_back(entry.id);
    }
    return ids;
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
                const std::string id = ids.Published(save, view);
                if (id.empty()) { complete = false; continue; }
                Character c{id, view.name, int(view.klass), SaveModel::DisplayedLevel(view.level_stored), view.difficulty,
                            integrity_of(save.title_id, save.dir_name, id)};
                if (c.name.empty()) c.name = std::string(ClassName(view.klass));
                const auto [it, added] = by_id.emplace(id, c);
                if (added) continue;
                // Copies of one character (another container or title) share its integrity; the furthest copy is shown.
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
    for (const Character& c : snapshot.characters) {
        const auto it = unknown.find(c.id);
        reasons.push_back(it == unknown.end() ? IntegrityUnknown::kNone : it->second);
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
    const std::filesystem::path root = user_dir / std::string(kSavedataFolder);
    for (auto it = std::filesystem::recursive_directory_iterator(root, error); !error && it != std::filesystem::end(it);
         it.increment(error)) {
        if (it->path().filename() != "SAVE0.DAT") continue;
        std::error_code e;
        const auto size = it->file_size(e);
        const auto ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(it->last_write_time(e).time_since_epoch());
        parts.push_back(it->path().generic_string() + ' ' + std::to_string(size) + ' ' + std::to_string(int64_t(ticks.count())));
    }
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (const std::string& part : parts) out += part + '\n';
    return out;
}

} // namespace dcp::character_sync
