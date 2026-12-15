#include "character_integrity.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

#include "character_sync.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
#include <thread>

namespace dcp {
namespace {

constexpr uint32_t kMagic = 0x49504344; // "DCPI"
constexpr uint32_t kVersion = 1;
constexpr uint32_t kScopedVersion = 2;
constexpr uint32_t kCharacterUnresolvedVersion = 3;
constexpr uint32_t kAwaitingSaveVersion = 4;
constexpr size_t kScopeChars = 32;
constexpr size_t kTitleChars = 15;
constexpr size_t kDirChars = 31;
constexpr int kMarkAttempts = 3;
constexpr auto kLockWait = std::chrono::milliseconds(1500);

void Put32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(value >> (8 * i)));
}

void PutText(std::vector<uint8_t>& out, std::string_view text) {
    out.push_back(uint8_t(text.size()));
    out.insert(out.end(), text.begin(), text.end());
}

class Cursor {
public:
    explicit Cursor(std::span<const uint8_t> bytes) : bytes_(bytes) {}
    bool U32(uint32_t& v) {
        if (at_ + 4 > bytes_.size()) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t(bytes_[at_++]) << (8 * i);
        return true;
    }
    bool Text(std::string& v) {
        if (at_ + 1 > bytes_.size()) return false;
        const size_t n = bytes_[at_++];
        if (at_ + n > bytes_.size()) return false;
        v.assign(reinterpret_cast<const char*>(bytes_.data() + at_), n);
        at_ += n;
        return true;
    }
    bool done() const { return at_ == bytes_.size(); }

private:
    std::span<const uint8_t> bytes_;
    size_t at_ = 0;
};

bool ValidName(std::string_view text, size_t max) {
    return !text.empty() && text.size() <= max && text.front() != '.' &&
           std::ranges::all_of(text, [](char c) { return c > 0x20 && c < 0x7F && c != '/' && c != '\\' && c != '|'; });
}

std::optional<std::vector<uint8_t>> ReadAll(const std::filesystem::path& path, bool& readable) {
    std::error_code ec;
    readable = true;
    if (!std::filesystem::exists(path, ec)) {
        readable = !ec;
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        readable = false;
        return std::nullopt;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) readable = false;
    return bytes;
}

// The launcher and the game can both write the file: each writer has its own temporary name.
std::filesystem::path TemporaryFor(const std::filesystem::path& path) {
    static std::atomic<uint64_t> counter{0};
    const uint64_t stamp = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
    return path.string() + ".tmp" + std::to_string(stamp ^ (counter.fetch_add(1) << 48));
}

bool WriteAtomic(const std::filesystem::path& path, const std::vector<uint8_t>& bytes, std::string& why) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path temporary = TemporaryFor(path);
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        if (!out.flush()) {
            out.close();
            std::filesystem::remove(temporary, ec);
            why = "the online integrity file could not be written: the temporary file cannot be created or filled";
            return false;
        }
    }
    std::filesystem::rename(temporary, path, ec);
    if (!ec) return true;
    why = "the online integrity file could not be replaced: " + ec.message() + " (" + std::to_string(ec.value()) + ")";
    std::filesystem::remove(temporary, ec);
    return false;
}

// The launcher and every game process hold this OS lock around a read-modify-write of the file, so a rename never
// replaces marks the writer did not read. The OS releases it when a process dies; the lock file itself is never removed.
class WriteLock {
public:
    explicit WriteLock(const std::filesystem::path& store) {
        std::error_code ec;
        std::filesystem::create_directories(store.parent_path(), ec);
        const std::filesystem::path path = store.string() + ".lock";
        const auto give_up = std::chrono::steady_clock::now() + kLockWait;
#ifdef _WIN32
        handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) return;
        for (;;) {
            OVERLAPPED at{};
            if (LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at)) {
                held_ = true;
                return;
            }
            if (std::chrono::steady_clock::now() >= give_up) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
#else
        fd_ = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd_ < 0) return;
        for (;;) {
            if (flock(fd_, LOCK_EX | LOCK_NB) == 0) {
                held_ = true;
                return;
            }
            if (std::chrono::steady_clock::now() >= give_up) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
#endif
    }
    ~WriteLock() {
#ifdef _WIN32
        if (handle_ == INVALID_HANDLE_VALUE) return;
        if (held_) {
            OVERLAPPED at{};
            UnlockFileEx(handle_, 0, 1, 0, &at);
        }
        CloseHandle(handle_);
#else
        if (fd_ < 0) return;
        if (held_) flock(fd_, LOCK_UN);
        close(fd_);
#endif
    }
    WriteLock(const WriteLock&) = delete;
    WriteLock& operator=(const WriteLock&) = delete;
    bool held() const { return held_; }

private:
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
    bool held_ = false;
};

} // namespace

bool WithCharacterFileLock(const std::filesystem::path& file, const std::function<bool()>& work) {
    const WriteLock lock(file);
    return lock.held() && work();
}

bool ValidSaveKey(const SaveKey& key) {
    return ValidName(key.title_id, kTitleChars) && ValidName(key.save_dir, kDirChars);
}

std::filesystem::path CharacterIntegrityStorePath(const std::filesystem::path& user_dir) {
    return user_dir / "online_integrity.dat";
}

bool ValidScope(std::string_view scope) {
    return scope == kSharedScope || character_sync::PublishedId(scope) ||
           (scope.size() == kScopeChars && scope.find_first_not_of("0123456789abcdef") == std::string_view::npos);
}

uint32_t CharacterIntegrityStore::SaveWideFlags(const SaveKey& key) const {
    for (const auto& [stored, flags] : entries_) {
        if (stored == key) return flags;
    }
    return 0;
}

uint32_t CharacterIntegrityStore::Flags(const SaveKey& key) const {
    uint32_t flags = SaveWideFlags(key);
    for (const ScopedMark& mark : scoped_) {
        if (mark.save == key) flags |= mark.flags & kIntegrityKnownBits;
    }
    return flags;
}

uint32_t CharacterIntegrityStore::TitleFlags(std::string_view title_id) const {
    uint32_t flags = 0;
    for (const auto& [stored, bits] : entries_) {
        if (stored.title_id == title_id) flags |= bits;
    }
    for (const ScopedMark& mark : scoped_) {
        if (mark.save.title_id == title_id) flags |= mark.flags & kIntegrityKnownBits;
    }
    return flags;
}

uint32_t CharacterIntegrityStore::ScopeFlags(const SaveKey& key, std::string_view scope) const {
    for (const ScopedMark& mark : scoped_) {
        if (mark.save == key && mark.scope == scope) return mark.flags;
    }
    return 0;
}

void CharacterIntegrityStore::MarkScope(const SaveKey& key, std::string_view scope, uint32_t bits) {
    bits &= kIntegrityScopedBits;
    if (bits == 0 || !ValidSaveKey(key) || !ValidScope(scope)) return;
    const std::string name(scope);
    const auto at = std::ranges::find_if(scoped_, [&](const ScopedMark& m) { return !(std::tie(m.save, m.scope) < std::tie(key, name)); });
    if (at != scoped_.end() && at->save == key && at->scope == name) {
        at->flags |= bits;
    } else {
        scoped_.insert(at, {key, name, bits});
    }
}

void CharacterIntegrityStore::UnmarkScope(const SaveKey& key, std::string_view scope, uint32_t bits) {
    const auto at = std::ranges::find_if(scoped_, [&](const ScopedMark& m) { return m.save == key && m.scope == scope; });
    if (at == scoped_.end()) return;
    at->flags &= ~bits;
    if (at->flags == 0) scoped_.erase(at);
}

int CharacterIntegrityStore::ScopeIntegrity(const SaveKey& key, std::string_view scope, IntegrityUnknown* why) const {
    const auto unknown = [&](IntegrityUnknown reason) {
        if (why) *why = reason;
        return -1;
    };
    if (why) *why = IntegrityUnknown::kNone;
    const uint32_t own = ScopeFlags(key, scope);
    if (own & kIntegrityKnownBits) return int(own & kIntegrityKnownBits);
    if (own & kIntegrityUnresolved)
        return unknown(own & kIntegrityUnattributed ? IntegrityUnknown::kUnresolvedHistory : IntegrityUnknown::kAmbiguousCheat);
    if (SaveWideFlags(key)) return unknown(IntegrityUnknown::kSaveWideMark);
    const uint32_t shared = ScopeFlags(key, kSharedScope);
    if (shared & kIntegrityUnresolved)
        return unknown(shared & kIntegrityAwaitingSave ? IntegrityUnknown::kAwaitingSave : IntegrityUnknown::kUnresolvedCheat);
    return 0;
}

bool CharacterIntegrityStore::NarrowUnresolved(const SaveKey& key, std::span<const std::string> candidates, bool saved) {
    const uint32_t shared = ScopeFlags(key, kSharedScope);
    if (!(shared & kIntegrityUnresolved) || ((shared & kIntegrityAwaitingSave) && !saved)) return false;
    for (const std::string& id : candidates) MarkScope(key, id, kIntegrityUnresolved | kIntegrityUnattributed);
    UnmarkScope(key, kSharedScope, kIntegrityUnresolved | kIntegrityAwaitingSave);
    MarkScope(key, kSharedScope, kIntegrityUnattributed);
    return true;
}

bool CharacterIntegrityStore::MigrateSaveWide(const SaveKey& key, std::span<const std::string> edited) {
    const uint32_t save_wide = SaveWideFlags(key);
    // No character is proven: the save-wide mark stays, so every character of the container reads unknown rather than
    // clean.
    if (!save_wide || edited.empty()) return false;
    for (const std::string& id : edited) MarkScope(key, id, kIntegrityInventoryEditorUsed);
    MarkScope(key, kSharedScope, save_wide | kIntegrityUnattributed);
    std::erase_if(entries_, [&](const auto& entry) { return entry.first == key; });
    return true;
}

void CharacterIntegrityStore::Mark(const SaveKey& key, uint32_t bits) {
    bits &= kIntegrityKnownBits;
    if (bits == 0 || !ValidSaveKey(key)) return;
    const auto at = std::ranges::lower_bound(entries_, key, {}, &std::pair<SaveKey, uint32_t>::first);
    if (at != entries_.end() && at->first == key) {
        at->second |= bits;
    } else {
        entries_.insert(at, {key, bits});
    }
}

std::vector<uint8_t> CharacterIntegrityStore::Serialize() const {
    std::vector<uint8_t> out;
    Put32(out, kMagic);
    const bool character_unresolved = std::ranges::any_of(scoped_, [](const ScopedMark& mark) {
        return mark.scope != kSharedScope && (mark.flags & kIntegrityUnresolved);
    });
    const bool awaiting = std::ranges::any_of(scoped_, [](const ScopedMark& mark) { return mark.flags & kIntegrityAwaitingSave; });
    Put32(out, scoped_.empty() ? kVersion
               : awaiting      ? kAwaitingSaveVersion
               : character_unresolved ? kCharacterUnresolvedVersion
                                      : kScopedVersion);
    Put32(out, uint32_t(entries_.size()));
    for (const auto& [key, flags] : entries_) {
        PutText(out, key.title_id);
        PutText(out, key.save_dir);
        Put32(out, flags);
    }
    if (scoped_.empty()) return out;
    Put32(out, uint32_t(scoped_.size()));
    for (const ScopedMark& mark : scoped_) {
        PutText(out, mark.save.title_id);
        PutText(out, mark.save.save_dir);
        PutText(out, mark.scope);
        Put32(out, mark.flags);
    }
    return out;
}

bool CharacterIntegrityStore::Parse(std::span<const uint8_t> bytes) {
    Cursor in(bytes);
    uint32_t magic = 0, version = 0, count = 0;
    if (!in.U32(magic) || magic != kMagic || !in.U32(version)) {
        error_ = "unrecognized online integrity data";
        return false;
    }
    if (version != kVersion && version != kScopedVersion && version != kCharacterUnresolvedVersion &&
        version != kAwaitingSaveVersion) {
        error_ = "online integrity file version " + std::to_string(version) + " is not supported";
        return false;
    }
    if (!in.U32(count)) {
        error_ = "online integrity file is truncated";
        return false;
    }
    std::vector<std::pair<SaveKey, uint32_t>> entries;
    for (uint32_t i = 0; i < count; ++i) {
        SaveKey key;
        uint32_t flags = 0;
        if (!in.Text(key.title_id) || !in.Text(key.save_dir) || !in.U32(flags)) {
            error_ = "online integrity file is truncated";
            return false;
        }
        const bool ordered = entries.empty() || entries.back().first < key;
        if (!ValidSaveKey(key) || flags == 0 || (flags & ~kIntegrityKnownBits) != 0 || !ordered) {
            error_ = "online integrity file has a malformed entry";
            return false;
        }
        entries.emplace_back(std::move(key), flags);
    }
    std::vector<ScopedMark> scoped;
    if (version != kVersion) {
        if (!in.U32(count)) {
            error_ = "online integrity file is truncated";
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            ScopedMark mark;
            if (!in.Text(mark.save.title_id) || !in.Text(mark.save.save_dir) || !in.Text(mark.scope) || !in.U32(mark.flags)) {
                error_ = "online integrity file is truncated";
                return false;
            }
            const bool ordered =
                scoped.empty() || std::tie(scoped.back().save, scoped.back().scope) < std::tie(mark.save, mark.scope);
            if (!ValidSaveKey(mark.save) || !ValidScope(mark.scope) || mark.flags == 0 ||
                (mark.flags & ~kIntegrityScopedBits) != 0 || !ordered) {
                error_ = "online integrity file has a malformed entry";
                return false;
            }
            scoped.push_back(std::move(mark));
        }
        if (scoped.empty()) {
            error_ = "online integrity file has a malformed entry";
            return false;
        }
    }
    if (!in.done()) {
        error_ = "online integrity file has trailing data";
        return false;
    }
    entries_ = std::move(entries);
    scoped_ = std::move(scoped);
    error_.clear();
    return true;
}

bool CharacterIntegrityStore::Load() {
    entries_.clear();
    scoped_.clear();
    error_.clear();
    bool readable = true;
    const std::optional<std::vector<uint8_t>> bytes = ReadAll(path_, readable);
    if (!readable) {
        error_ = "the online integrity file cannot be read";
        return false;
    }
    return !bytes || Parse(*bytes);
}

bool CharacterIntegrityStore::Save() const {
    if (!error_.empty()) return false;
    std::string why;
    if (WriteAtomic(path_, Serialize(), why)) return true;
    error_ = std::move(why);
    return false;
}

MarkResult MarkSaveIntegrity(const std::filesystem::path& user_dir, const SaveKey& key, uint32_t bits, std::string* error) {
    bits &= kIntegrityKnownBits;
    if (bits == 0 || !ValidSaveKey(key)) {
        if (error) *error = "invalid save key";
        return MarkResult::kFailed;
    }
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user_dir));
    const WriteLock lock(store.path());
    if (!lock.held()) {
        if (error) *error = "the online integrity file is busy";
        return MarkResult::kFailed;
    }
    bool wrote = false;
    for (int attempt = 0; attempt < kMarkAttempts; ++attempt) {
        if (!store.Load()) break;
        const auto& entries = store.entries();
        const auto stored = std::ranges::find(entries, key, &std::pair<SaveKey, uint32_t>::first);
        if (stored != entries.end() && (stored->second & bits) == bits) return wrote ? MarkResult::kMarked : MarkResult::kAlreadySet;
        store.Mark(key, bits);
        if (!store.Save()) break;
        wrote = true;
    }
    if (error) *error = store.error().empty() ? "the online integrity file could not be written" : store.error();
    return MarkResult::kFailed;
}

MarkResult MarkIntegrityScopes(const std::filesystem::path& user_dir, const SaveKey& key, std::span<const std::string> scopes,
                               uint32_t bits, std::string* error, std::vector<AddedMark>* added) {
    bits &= kIntegrityScopedBits;
    const bool valid = bits != 0 && ValidSaveKey(key) && !scopes.empty() &&
                       std::ranges::all_of(scopes, [](const std::string& scope) { return ValidScope(scope); });
    if (!valid) {
        if (error) *error = "invalid save key or scope";
        return MarkResult::kFailed;
    }
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user_dir));
    const WriteLock lock(store.path());
    if (!lock.held()) {
        if (error) *error = "the online integrity file is busy";
        return MarkResult::kFailed;
    }
    std::vector<AddedMark> fresh;
    bool wrote = false;
    for (int attempt = 0; attempt < kMarkAttempts; ++attempt) {
        if (!store.Load()) break;
        const bool marked = std::ranges::all_of(scopes, [&](const std::string& scope) {
            return (store.ScopeFlags(key, scope) & bits) == bits;
        });
        if (marked) {
            if (added) *added = std::move(fresh);
            return wrote ? MarkResult::kMarked : MarkResult::kAlreadySet;
        }
        for (const std::string& scope : scopes) {
            const uint32_t missing = bits & ~store.ScopeFlags(key, scope);
            if (!missing) continue;
            const auto known = std::ranges::find(fresh, scope, &AddedMark::first);
            if (known != fresh.end()) known->second |= missing;
            else fresh.emplace_back(scope, missing);
            store.MarkScope(key, scope, bits);
        }
        if (!store.Save()) break;
        wrote = true;
    }
    if (added) *added = std::move(fresh);
    if (error) *error = store.error().empty() ? "the online integrity file could not be written" : store.error();
    return MarkResult::kFailed;
}

bool UnmarkIntegrityScopes(const std::filesystem::path& user_dir, const SaveKey& key, std::span<const AddedMark> added) {
    if (added.empty()) return true;
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user_dir));
    const WriteLock lock(store.path());
    if (!lock.held() || !store.Load()) return false;
    for (const auto& [scope, bits] : added) store.UnmarkScope(key, scope, bits);
    return store.Save();
}

std::optional<std::string> CharacterScope(const SaveModel& model, const CharacterView& character) {
    if (!character.present || character.record_offset + kCharIdentity + kCharIdentityBytes > model.bytes().size()) {
        return std::nullopt;
    }
    const auto identity = model.bytes().subspan(character.record_offset + kCharIdentity, kCharIdentityBytes);
    return character_sync::IdentityOf(std::span<const uint8_t, kCharIdentityBytes>(identity), int(character.klass));
}

namespace {

// The game's own record starts 0xD0 into the editor's record (see kCharDifficulty), so a character's bytes are those.
constexpr size_t kGameRecordStart = 0xD0;

struct CharacterBytes {
    size_t begin, end;
    std::string scope;
};

std::vector<CharacterBytes> PresentCharacters(const SaveModel& model, const EditIdentity& identity) {
    std::vector<CharacterBytes> ranges;
    for (const DataSlotView& slot : model.slots()) {
        for (const CharacterView& character : slot.characters) {
            if (!character.present) continue;
            const std::string scope = identity ? identity(character) : CharacterScope(model, character).value_or("");
            if (scope.empty() && !identity) continue;
            const size_t begin = character.record_offset + kGameRecordStart;
            ranges.push_back({begin, begin + kCharacterStride, scope.empty() ? std::string(kSharedScope) : scope});
        }
    }
    return ranges;
}

} // namespace

std::vector<std::string> GameplayEditScopes(const SaveModel& before, const SaveModel& after, const EditIdentity& identity) {
    const std::span<const uint8_t> old_bytes = before.bytes();
    std::vector<uint8_t> masked(after.bytes().begin(), after.bytes().end());
    std::set<std::string> scopes;
    if (!before.valid() || masked.size() != old_bytes.size()) {
        for (const SaveModel* model : {&before, &after}) {
            for (CharacterBytes& character : PresentCharacters(*model, identity)) scopes.insert(std::move(character.scope));
        }
        scopes.insert(std::string(kSharedScope));
        return {scopes.begin(), scopes.end()};
    }
    const auto restore = [&](size_t offset, size_t length) {
        std::copy_n(old_bytes.begin() + std::ptrdiff_t(offset), length, masked.begin() + std::ptrdiff_t(offset));
    };
    restore(kSaveCrcOffset, kSaveMagicOffset);
    for (const DataSlotView& slot : before.slots()) {
        for (const CharacterView& character : slot.characters) {
            if (!character.present) continue;
            restore(character.record_offset + kCharName, kCharNameBytes);
            restore(character.record_offset + kCharNameSecond, kCharNameBytes);
            restore(character.record_offset + kCharColor, 1);
        }
    }
    std::vector<CharacterBytes> characters = PresentCharacters(before, identity);
    for (CharacterBytes& added : PresentCharacters(after, identity)) {
        if (std::ranges::none_of(characters, [&](const CharacterBytes& c) { return c.begin == added.begin; }))
            characters.push_back(std::move(added));
    }
    for (size_t at = 0; at < masked.size(); ++at) {
        if (masked[at] == old_bytes[at]) continue;
        const auto owner = std::ranges::find_if(characters, [&](const CharacterBytes& c) { return at >= c.begin && at < c.end; });
        if (owner == characters.end()) {
            scopes.insert(std::string(kSharedScope));
            continue;
        }
        scopes.insert(owner->scope);
        at = owner->end - 1;
    }
    return {scopes.begin(), scopes.end()};
}

std::vector<std::string> OverrideEvidenceScopes(const CharacterOverrideStore& overrides, const DiscoveredSave& save,
                                               const character_sync::CharacterIds* ids) {
    std::vector<std::string> scopes;
    if (!save.model.valid()) return scopes;
    if (ids) {
        for (size_t slot = 0; slot < save.model.slots().size(); ++slot) {
            for (const CharacterView& character : save.model.slots()[slot].characters) {
                if (!character.present) continue;
                const auto id = ids->Published(save, character);
                if (id.empty()) continue;
                const CustomKey key{save.title_id, save.dir_name, int(slot), character.slot, character.klass};
                const auto value = overrides.Find(key, id, ids->PermitsLegacy(save, character));
                const auto identity = save.model.bytes().subspan(character.record_offset + kCharIdentity, kCharIdentityBytes);
                if (value && value->Any() && value->BelongsTo(identity)) scopes.push_back(id);
            }
        }
        return scopes;
    }
    for (const auto& [key, entry] : overrides.entries()) {
        if (!entry.Any() || key.title_id != save.title_id || key.save_dir != save.dir_name) continue;
        const CharacterView* character = save.model.Character(key.data_slot, key.character_slot);
        if (!character || !character->present || character->klass != key.klass) continue;
        const std::span<const uint8_t> identity =
            save.model.bytes().subspan(character->record_offset + kCharIdentity, kCharIdentityBytes);
        if (!entry.Bound() || !entry.BelongsTo(identity)) continue;
        const std::optional<std::string> scope = CharacterScope(save.model, *character);
        if (scope && std::ranges::find(scopes, *scope) == scopes.end()) scopes.push_back(*scope);
    }
    return scopes;
}

std::optional<std::vector<std::string>> UnresolvedCandidates(std::span<const DiscoveredSave> saves,
                                                             const character_sync::CharacterIds& ids, const SaveKey& key) {
    if (!ids.ready()) return std::nullopt;
    std::vector<std::string> candidates;
    bool found = false;
    for (const DiscoveredSave& save : saves) {
        if (save.title_id != key.title_id || save.dir_name != key.save_dir) continue;
        if (!save.error.empty() || !save.model.valid()) return std::nullopt;
        found = true;
        for (const DataSlotView& slot : save.model.slots()) {
            for (const CharacterView& character : slot.characters) {
                if (!character.present || !CharacterScope(save.model, character)) continue;
                std::string id = ids.Published(save, character);
                if (id.empty()) return std::nullopt;
                if (std::ranges::find(candidates, id) == candidates.end()) candidates.push_back(std::move(id));
            }
        }
    }
    if (!found) return std::nullopt;
    return candidates;
}

namespace {

// Shared unresolved cheats of the title that a read may narrow: an awaiting one waits for the game's next save.
std::vector<SaveKey> NarrowableUnresolved(const CharacterIntegrityStore& store, std::string_view title_id) {
    std::vector<SaveKey> keys;
    for (const ScopedMark& mark : store.scoped()) {
        if (mark.scope == kSharedScope && mark.save.title_id == title_id && (mark.flags & kIntegrityUnresolved) &&
            !(mark.flags & kIntegrityAwaitingSave))
            keys.push_back(mark.save);
    }
    return keys;
}

void LogNarrowed(const SaveKey& key, size_t candidates) {
    std::printf("Character integrity: the unattributed cheat in %s/%s now covers only the %zu character(s) it held; "
                "characters created later are not affected\n", key.title_id.c_str(), key.save_dir.c_str(), candidates);
}

} // namespace

std::optional<CharacterIntegrityStore> LoadCharacterIntegrity(const std::filesystem::path& user_dir, std::span<const DiscoveredSave> saves,
                                                std::string_view title_id, std::string* error) {
    const auto fail = [&](std::string why) -> std::optional<CharacterIntegrityStore> {
        if (error) *error = std::move(why);
        return std::nullopt;
    };
    if (title_id.empty()) return fail("no title");
    CharacterOverrideStore overrides(CharacterOverrideStorePath(user_dir));
    if (!overrides.Load()) return fail("character_overrides.dat: " + overrides.error());
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user_dir));
    // The lineage file has its own lock, taken before this one as every other caller does.
    const bool narrowable = store.Load() && !NarrowableUnresolved(store, title_id).empty();
    const std::optional<character_sync::CharacterIds> ids = overrides.entries().empty() && !narrowable ? std::nullopt
        : std::optional<character_sync::CharacterIds>(std::in_place, user_dir, saves);
    const WriteLock lock(store.path());
    for (int attempt = 0; attempt < kMarkAttempts; ++attempt) {
        if (!store.Load()) return fail("online_integrity.dat: " + store.error());
        bool changed = false;
        for (const DiscoveredSave& save : saves) {
            if (save.title_id != title_id || !save.model.valid()) continue;
            const SaveKey key{save.title_id, save.dir_name};
            const std::vector<std::string> edited =
                overrides.entries().empty() ? std::vector<std::string>{} : OverrideEvidenceScopes(overrides, save, ids ? &*ids : nullptr);
            for (const std::string& scope : edited) {
                if (store.ScopeFlags(key, scope) & kIntegrityInventoryEditorUsed) continue;
                store.MarkScope(key, scope, kIntegrityInventoryEditorUsed);
                changed = true;
            }
            changed |= store.MigrateSaveWide(key, edited);
        }
        for (const SaveKey& key : ids ? NarrowableUnresolved(store, title_id) : std::vector<SaveKey>{}) {
            const std::optional<std::vector<std::string>> candidates = UnresolvedCandidates(saves, *ids, key);
            if (!candidates || !store.NarrowUnresolved(key, *candidates, false)) continue;
            if (attempt == 0) LogNarrowed(key, candidates->size());
            changed = true;
        }
        // Without the lock the recorded evidence is still read, and written by the next caller that gets it.
        if (!changed || !lock.held() || store.Save()) return store;
    }
    return fail("online_integrity.dat could not be written");
}

std::optional<uint32_t> SaveIntegrityFlags(const std::filesystem::path& user_dir, std::span<const DiscoveredSave> saves,
                                           std::string_view title_id, std::string_view save_dir) {
    const auto flags_of = [&](const CharacterIntegrityStore& store) {
        return save_dir.empty() ? store.TitleFlags(title_id) : store.Flags({std::string(title_id), std::string(save_dir)});
    };
    if (const std::optional<CharacterIntegrityStore> store = LoadCharacterIntegrity(user_dir, saves, title_id)) return flags_of(*store);
    // Without character_overrides.dat the state is unknown, unless the Editor bit is recorded already.
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user_dir));
    if (title_id.empty() || !store.Load()) return std::nullopt;
    const uint32_t flags = flags_of(store);
    return flags & kIntegrityInventoryEditorUsed ? std::optional<uint32_t>(flags) : std::nullopt;
}

int SessionIntegrityFlags(const std::filesystem::path& user_dir, std::string_view title_id, std::string_view save_dir) {
    if (title_id.empty()) return -1;
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user_dir, title_id);
    const std::optional<uint32_t> flags = SaveIntegrityFlags(user_dir, saves, title_id, save_dir);
    return flags ? int(*flags) : -1;
}

int MergeCharacterIntegrity(int a, int b) {
    if (a > 0 || b > 0) return std::max(a, 0) | std::max(b, 0);
    return a < 0 || b < 0 ? -1 : 0;
}

int CharacterIntegrityReader::Scope(const SaveKey& key, std::string_view scope, IntegrityUnknown* why) {
    auto it = std::ranges::find(stores_, key.title_id, &std::pair<std::string, std::optional<CharacterIntegrityStore>>::first);
    if (it == stores_.end()) {
        std::string error;
        stores_.emplace_back(key.title_id, LoadCharacterIntegrity(user_dir_, saves_, key.title_id, &error));
        it = stores_.end() - 1;
        if (!it->second) errors_.push_back(key.title_id + ": " + error);
    }
    if (it->second) return it->second->ScopeIntegrity(key, scope, why);
    if (why) *why = IntegrityUnknown::kStoreUnreadable;
    return -1;
}

int CharacterIntegrityReader::Character(const SaveKey& reference, std::string_view id, IntegrityUnknown* why) {
    if (why) *why = IntegrityUnknown::kNone;
    const std::string published = ids_.Resolve(reference.title_id, reference.save_dir, id);
    if (published.empty()) {
        if (why) *why = IntegrityUnknown::kNoIdentity;
        return -1;
    }
    int merged = 0;
    IntegrityUnknown first_unknown = IntegrityUnknown::kNone;
    for (const DiscoveredSave& save : saves_) {
        if (!save.model.valid()) continue;
        const SaveKey key{save.title_id, save.dir_name};
        for (const DataSlotView& slot : save.model.slots()) {
            for (const CharacterView& character : slot.characters) {
                if (!character.present || ids_.Published(save, character) != published) continue;
                IntegrityUnknown reason = IntegrityUnknown::kNone;
                int flags = Scope(key, published, &reason);
                const auto native = CharacterScope(save.model, character);
                if (native && ids_.PermitsLegacy(save, character)) {
                    IntegrityUnknown legacy = IntegrityUnknown::kNone;
                    flags = MergeCharacterIntegrity(flags, Scope(key, *native, &legacy));
                    if (flags < 0 && reason == IntegrityUnknown::kNone) reason = legacy;
                } else if (flags == 0 && native) {
                    // A mark under the game identity names this character when no other one of the save shares it.
                    const int by_identity = Scope(key, *native);
                    if (by_identity > 0 && !SharesIdentity(save, character, *native)) {
                        flags = by_identity;
                    } else if (by_identity > 0 || TwinHasMarks(save, character, *native)) {
                        flags = -1;
                        reason = IntegrityUnknown::kSharedIdentity;
                    }
                }
                if (flags < 0 && first_unknown == IntegrityUnknown::kNone) first_unknown = reason;
                merged = MergeCharacterIntegrity(merged, flags);
            }
        }
    }
    if (merged < 0 && why) *why = first_unknown;
    return merged;
}

bool CharacterIntegrityReader::TwinHasMarks(const DiscoveredSave& save, const CharacterView& character, std::string_view native) {
    const SaveKey key{save.title_id, save.dir_name};
    for (const DataSlotView& slot : save.model.slots()) {
        for (const CharacterView& other : slot.characters) {
            if (!other.present || other.record_offset == character.record_offset) continue;
            if (CharacterScope(save.model, other) != native) continue;
            const std::string twin = ids_.Published(save, other);
            if (!twin.empty() && Scope(key, twin) != 0) return true;
        }
    }
    return false;
}

bool CharacterIntegrityReader::SharesIdentity(const DiscoveredSave& save, const CharacterView& character,
                                              std::string_view native) const {
    for (const DataSlotView& slot : save.model.slots()) {
        for (const CharacterView& other : slot.characters) {
            if (other.present && other.record_offset != character.record_offset && CharacterScope(save.model, other) == native)
                return true;
        }
    }
    return false;
}

const char* IntegrityUnknownText(IntegrityUnknown why) {
    switch (why) {
    case IntegrityUnknown::kNone: return "not unknown";
    case IntegrityUnknown::kStoreUnreadable: return "integrity state unreadable";
    case IntegrityUnknown::kSaveWideMark: return "save-wide mark";
    case IntegrityUnknown::kUnresolvedCheat: return "unattributed cheat in the save";
    case IntegrityUnknown::kUnresolvedHistory: return "unattributed cheat in the save, kept for the characters it may have reached";
    case IntegrityUnknown::kAwaitingSave: return "unattributed cheat in the save until the game saves";
    case IntegrityUnknown::kAmbiguousCheat: return "cheat on a character with the same game identity";
    case IntegrityUnknown::kSharedIdentity: return "marked character with the same game identity";
    case IntegrityUnknown::kNoIdentity: return "no character id";
    }
    return "unknown";
}

std::string DescribeCharacterIntegrity(std::span<const character_sync::Character> characters,
                                       std::span<const IntegrityUnknown> unknown_reasons,
                                       std::span<const std::string> store_errors) {
    int states[5] = {}; // clean, cheats, Editor, both, unknown
    std::map<IntegrityUnknown, int> reasons;
    for (size_t i = 0; i < characters.size(); ++i) {
        const int integrity = characters[i].integrity;
        ++states[integrity >= 0 && integrity <= 3 ? integrity : 4];
        if (integrity < 0 || integrity > 3)
            ++reasons[i < unknown_reasons.size() ? unknown_reasons[i] : IntegrityUnknown::kNone];
    }
    std::string line = "Leaderboards: character integrity: " + std::to_string(states[0]) + " clean, " +
                       std::to_string(states[1]) + " cheats, " + std::to_string(states[2]) + " Editor, " +
                       std::to_string(states[3]) + " cheats and Editor, " + std::to_string(states[4]) + " unknown";
    if (!reasons.empty()) {
        line += " (";
        bool first = true;
        for (const auto& [why, count] : reasons) {
            line += (first ? "" : ", ") + std::to_string(count) + ' ' + IntegrityUnknownText(why);
            first = false;
        }
        line += ')';
    }
    for (const std::string& error : store_errors) line += "; " + error;
    return line;
}

} // namespace dcp

namespace {

// The runtime's C callers hold pthread mutexes and run on game threads: no C++ exception may unwind into them.
template <typename Body>
int CBoundary(const char* function, int failed, Body&& body) {
    try {
        return body();
    } catch (const std::exception& error) {
        std::printf("Character integrity: %s failed: %s\n", function, error.what());
        return failed;
    }
}

} // namespace

extern "C" int dcp_session_integrity_flags(const char* user_dir, const char* title_id, const char* save_dir) {
    if (!user_dir || !title_id) return -1;
    return CBoundary(__func__, -1, [&] { return dcp::SessionIntegrityFlags(user_dir, title_id, save_dir ? save_dir : ""); });
}

extern "C" int dcp_character_integrity_mark(const char* user_dir, const char* title_id, const char* save_dir,
                                              const char* const* names, int count, unsigned bits) {
    if (!user_dir || !title_id || !save_dir || count <= 0 || !names) return 0;
    return CBoundary(__func__, 0, [&] {
        const auto saves = dcp::DiscoverSaves(user_dir, "");
        const dcp::character_sync::CharacterIds ids(user_dir, saves);
        if (!ids.ready()) return 0;
        std::vector<std::string> scopes, twins, unplaced;
        bool shared_named = false;
        for (int i = 0; i < count; ++i) {
            if (!names[i] || !dcp::ValidScope(names[i])) return 0;
            bool ambiguous = false;
            if (names[i] == dcp::kSharedScope) {
                shared_named = true;
            } else if (auto id = ids.Resolve(title_id, save_dir, names[i], &ambiguous); !id.empty()) {
                scopes.push_back(std::move(id));
            } else if (ambiguous) {
                for (std::string& twin : ids.Candidates(title_id, save_dir, names[i]))
                    if (std::ranges::find(twins, twin) == twins.end()) twins.push_back(std::move(twin));
            } else if (std::ranges::find(unplaced, names[i]) == unplaced.end()) {
                unplaced.emplace_back(names[i]);
            }
        }
        const dcp::SaveKey key{title_id, save_dir};
        const uint32_t known = bits & dcp::kIntegrityKnownBits;
        const std::array shared{std::string(dcp::kSharedScope)};
        const auto mark = [&](std::span<const std::string> marked, uint32_t marked_bits) {
            return marked.empty() || dcp::MarkIntegrityScopes(user_dir, key, marked, marked_bits) != dcp::MarkResult::kFailed;
        };
        // The container keeps the cheat either way; only the characters it may have reached read as unknown.
        if (!twins.empty()) {
            std::printf("Character integrity: a cheat reached one of %zu characters with the same game identity in %s/%s; "
                        "they read as unknown\n", twins.size(), title_id, save_dir);
            if (!mark(twins, dcp::kIntegrityUnresolved) || !mark(shared, known)) return 0;
        }
        // Not in the saved file yet (a new character, or a save being written): its game identity names it once it is.
        if (!unplaced.empty()) {
            std::printf("Character integrity: %zu character(s) of a cheat are not in the saved %s/%s yet; the cheat is kept under "
                        "their game identity\n", unplaced.size(), title_id, save_dir);
            if (!mark(unplaced, known)) return 0;
        }
        if (shared_named) {
            const uint32_t shared_bits = bits & dcp::kIntegrityUnresolved ? bits | dcp::kIntegrityAwaitingSave : bits;
            if (!mark(shared, shared_bits)) return 0;
        }
        return mark(scopes, known) ? 1 : 0;
    });
}

extern "C" int dcp_character_integrity_settle(const char* user_dir, const char* title_id, const char* save_dir) {
    if (!user_dir || !title_id || !save_dir) return 0;
    return CBoundary(__func__, 0, [&] {
        const dcp::SaveKey key{title_id, save_dir};
        if (!dcp::ValidSaveKey(key)) return 0;
        dcp::CharacterIntegrityStore store(dcp::CharacterIntegrityStorePath(user_dir));
        const auto awaiting = [&] { return (store.ScopeFlags(key, dcp::kSharedScope) & dcp::kIntegrityAwaitingSave) != 0; };
        if (!store.Load()) return 0;
        if (!awaiting()) return 1;
        const auto saves = dcp::DiscoverSaves(user_dir, "");
        const dcp::character_sync::CharacterIds ids(user_dir, saves);
        const std::optional<std::vector<std::string>> candidates = dcp::UnresolvedCandidates(saves, ids, key);
        if (!candidates) {
            std::printf("Character integrity: the unattributed cheat in %s/%s waits: the save or its character ids cannot be "
                        "read\n", title_id, save_dir);
            return 0;
        }
        bool narrowed = false;
        const bool settled = dcp::WithCharacterFileLock(store.path(), [&] {
            if (!store.Load()) return false;
            if (!awaiting()) return true;
            narrowed = store.NarrowUnresolved(key, *candidates, true) && store.Save();
            return narrowed;
        });
        if (narrowed) dcp::LogNarrowed(key, candidates->size());
        return settled ? 1 : 0;
    });
}

extern "C" int dcp_character_integrity(const char* user_dir, const char* title_id, const char* save_dir,
                                            const char* character) {
    if (!user_dir || !title_id || !save_dir || !character || !dcp::ValidScope(character)) return -1;
    return CBoundary(__func__, -1, [&] {
        const std::vector<dcp::DiscoveredSave> saves = dcp::DiscoverSaves(user_dir, "");
        dcp::CharacterIntegrityReader reader(user_dir, saves);
        return reader.Character(dcp::SaveKey{title_id, save_dir}, character);
    });
}
