#include "character_integrity.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>

#include "character_sync.h"
#include "net/crypto.h"
#include "net/json.h"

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
// Versions 3 and 4 (unresolved marks on characters, awaiting marks) are only read.
constexpr uint32_t kCurrentVersion = 5;
constexpr uint32_t kOneOfThese = kIntegrityUnresolved | kIntegrityUnattributed;
constexpr size_t kScopeChars = 32;
constexpr size_t kTitleChars = 15;
constexpr size_t kDirChars = 31;
constexpr int kMarkAttempts = 3;
constexpr auto kLockWait = kCharacterFileWait;
constexpr int kBackupNames = 8;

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
        readable = !std::filesystem::exists(path, ec) && !ec;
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
    explicit WriteLock(const std::filesystem::path& store, std::chrono::milliseconds wait = kLockWait) {
        std::error_code ec;
        std::filesystem::create_directories(store.parent_path(), ec);
        const std::filesystem::path path = store.string() + ".lock";
        const auto give_up = std::chrono::steady_clock::now() + wait;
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

bool WithCharacterFileLock(const std::filesystem::path& file, const std::function<bool()>& work, std::chrono::milliseconds wait) {
    const WriteLock lock(file, wait);
    return lock.held() && work();
}

bool SetDamagedFileAside(const std::filesystem::path& file, const char* feature) {
    constexpr int kBadNames = 8;
    for (int n = 0; n < kBadNames; ++n) {
        std::filesystem::path bad = file;
        bad += n ? ".bad" + std::to_string(n) : std::string(".bad");
        std::error_code error;
        if (std::filesystem::exists(bad, error) || error) continue;
        std::filesystem::rename(file, bad, error);
        if (error) return false;
        std::printf("%s: %s was unreadable and was moved to %s\n", feature, file.filename().string().c_str(), bad.filename().string().c_str());
        return true;
    }
    return false;
}

bool ValidSaveKey(const SaveKey& key) {
    return ValidName(key.title_id, kTitleChars) && ValidName(key.save_dir, kDirChars);
}

std::filesystem::path CharacterIntegrityStorePath(const std::filesystem::path& user_dir) {
    return user_dir / "online_integrity.dat";
}

std::filesystem::path PendingIntegrityPath(const std::filesystem::path& user_dir) {
    return user_dir / "online_integrity_pending.json";
}

namespace {

bool NativeScope(std::string_view scope) {
    return scope.size() == kScopeChars && scope.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

} // namespace

bool ValidScope(std::string_view scope) {
    return scope == kSharedScope || character_sync::PublishedId(scope) || NativeScope(scope);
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
    const std::array scopes{std::string(scope)};
    return ScopesIntegrity(key, scopes, why);
}

int CharacterIntegrityStore::ScopesIntegrity(const SaveKey& key, std::span<const std::string> scopes, IntegrityUnknown* why) const {
    const auto unknown = [&](IntegrityUnknown reason) {
        if (why) *why = reason;
        return -1;
    };
    if (why) *why = IntegrityUnknown::kNone;
    uint32_t own = 0;
    for (const std::string& scope : scopes) own |= ScopeFlags(key, scope);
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
    if (!save_wide) return false;
    for (const std::string& id : edited) MarkScope(key, id, kIntegrityInventoryEditorUsed);
    MarkScope(key, kSharedScope, save_wide | kIntegrityUnattributed | (edited.empty() ? kIntegrityRecovered : 0));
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

uint32_t CharacterIntegrityStore::SerializedVersion() const {
    const bool current = std::ranges::any_of(scoped_, [](const ScopedMark& mark) {
        return mark.flags & (kIntegrityUnresolved | kIntegrityAwaitingSave | kIntegrityRecovered);
    });
    return current ? kCurrentVersion : scoped_.empty() ? kVersion : kScopedVersion;
}

std::filesystem::path CharacterIntegrityStore::WitnessPath() const {
    return path_.string() + ".last";
}

std::vector<uint8_t> CharacterIntegrityStore::Serialize() const {
    std::vector<uint8_t> out;
    Put32(out, kMagic);
    Put32(out, SerializedVersion());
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

// Up to version 4 an unattributed cheat was kept on every character its container held. The file version, not the bits,
// tells those from the ambiguous cheats this build records. Every cheat those builds left unattributed also marked the
// shared scope; unresolved marks without it come from a lost lineage ledger and stay.
CharacterIntegrityStore::Migration CharacterIntegrityStore::RecoverHistory(uint32_t version, std::vector<ScopedMark>& marks) {
    Migration done;
    if (version >= kCurrentVersion) return done;
    std::set<SaveKey> collective;
    for (const ScopedMark& mark : marks)
        if (mark.scope == kSharedScope && (mark.flags & kIntegrityCheatUsed)) collective.insert(mark.save);
    std::set<SaveKey> recovered;
    for (ScopedMark& mark : marks) {
        const bool shared = mark.scope == kSharedScope;
        if (!shared && (mark.flags & kIntegrityKnownBits)) {
            ++done.proven;
            continue;
        }
        if (!collective.contains(mark.save) || !(mark.flags & kIntegrityUnresolved) || (mark.flags & kIntegrityAwaitingSave)) continue;
        if (shared) {
            mark.flags = (mark.flags & ~kIntegrityUnresolved) | kIntegrityUnattributed;
            recovered.insert(mark.save);
        } else if (mark.flags & kIntegrityUnattributed) {
            mark.flags = (mark.flags & ~kOneOfThese) | kIntegrityRecovered;
            ++done.recovered;
            recovered.insert(mark.save);
        }
    }
    for (ScopedMark& mark : marks)
        if (mark.scope == kSharedScope && recovered.contains(mark.save)) mark.flags |= kIntegrityRecovered;
    done.containers = int(recovered.size());
    if (done.containers) done.from = version;
    return done;
}

bool CharacterIntegrityStore::Parse(std::span<const uint8_t> bytes) {
    return Read(bytes, true);
}

bool CharacterIntegrityStore::Read(std::span<const uint8_t> bytes, bool recover) {
    problem_ = IntegrityUnknown::kStoreUnreadable;
    Cursor in(bytes);
    uint32_t magic = 0, version = 0, count = 0;
    if (!in.U32(magic) || magic != kMagic || !in.U32(version)) {
        error_ = "unrecognized online integrity data";
        return false;
    }
    if (version < kVersion || version > kCurrentVersion) {
        if (version > kCurrentVersion) problem_ = IntegrityUnknown::kNewerVersion;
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
    const uint32_t valid_bits = version < kCurrentVersion ? kIntegrityScopedBits & ~kIntegrityRecovered : kIntegrityScopedBits;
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
                (mark.flags & ~valid_bits) != 0 || !ordered) {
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
    migration_ = recover ? RecoverHistory(version, scoped) : Migration{};
    version_ = version;
    entries_ = std::move(entries);
    scoped_ = std::move(scoped);
    problem_ = IntegrityUnknown::kNone;
    error_.clear();
    return true;
}

bool CharacterIntegrityStore::Load() {
    entries_.clear();
    scoped_.clear();
    error_.clear();
    version_ = 0;
    problem_ = IntegrityUnknown::kNone;
    migration_ = {};
    bool readable = true;
    const std::optional<std::vector<uint8_t>> bytes = ReadAll(path_, readable);
    if (!readable) {
        problem_ = IntegrityUnknown::kReadFailure;
        error_ = "the online integrity file cannot be read";
        return false;
    }
    return (!bytes || Parse(*bytes)) && MergeWitness(bytes);
}

// Marks only grow: whatever the last write held and this file lacks is added back, so an older file put back, or a lost
// one, never makes a marked character clean.
bool CharacterIntegrityStore::MergeWitness(const std::optional<std::vector<uint8_t>>& stored) {
    bool readable = true;
    const std::optional<std::vector<uint8_t>> bytes = ReadAll(WitnessPath(), readable);
    if (!readable) {
        problem_ = IntegrityUnknown::kReadFailure;
        error_ = "the last written online integrity marks cannot be read";
        return false;
    }
    if (!bytes || bytes == stored) return true;
    CharacterIntegrityStore witness(WitnessPath());
    if (!witness.Read(*bytes, false)) {
        if (!stored || witness.problem_ == IntegrityUnknown::kNewerVersion) {
            problem_ = witness.problem_;
            error_ = "the last written online integrity marks cannot be used: " + witness.error_;
            return false;
        }
        static std::atomic<bool> told{false};
        if (!told.exchange(true))
            std::printf("Character integrity: the last written marks are ignored: %s\n", witness.error_.c_str());
        return true;
    }
    int added = 0;
    for (const auto& [key, flags] : witness.entries_) {
        if (flags & ~SaveWideFlags(key)) {
            Mark(key, flags);
            ++added;
        }
    }
    for (const ScopedMark& mark : witness.scoped_) {
        if (mark.flags & ~ScopeFlags(mark.save, mark.scope)) {
            MarkScope(mark.save, mark.scope, mark.flags);
            ++added;
        }
    }
    if (added == 0) return true;
    if (migration_.from == 0) migration_.from = version_ ? version_ : witness.version_;
    migration_.restored += added;
    return true;
}

bool CharacterIntegrityStore::KeepOriginal() const {
    bool readable = true;
    const std::optional<std::vector<uint8_t>> original = ReadAll(path_, readable);
    if (!readable) {
        error_ = "the online integrity file cannot be read to keep a copy of it";
        return false;
    }
    if (!original) return true;
    const bool written_here = ReadAll(WitnessPath(), readable) == original;
    for (int n = 0; n < kBackupNames; ++n) {
        std::filesystem::path backup = path_;
        backup += ".v" + std::to_string(version_) + (n ? "." + std::to_string(n) : std::string()) + ".bak";
        const std::optional<std::vector<uint8_t>> kept = ReadAll(backup, readable);
        // This build moves between versions 2 and 5 as marks come and go; only the first of its own files needs a copy.
        if (kept && (*kept == *original || written_here)) return true;
        if (kept || !readable) continue;
        std::string why;
        if (WriteAtomic(backup, *original, why)) return true;
        error_ = "the copy of the online integrity file could not be kept: " + why;
        return false;
    }
    error_ = "the copy of the online integrity file could not be kept: every backup name is taken";
    return false;
}

bool CharacterIntegrityStore::Save() const {
    if (!error_.empty()) return false;
    const std::vector<uint8_t> bytes = Serialize();
    const uint32_t written = SerializedVersion();
    const bool upgrade = version_ != 0 && version_ < kCurrentVersion && (migrated() || written > version_);
    if (upgrade && !KeepOriginal()) return false;
    const std::filesystem::path witness = WitnessPath();
    bool readable = true;
    const std::optional<std::vector<uint8_t>> last = ReadAll(witness, readable);
    std::string why;
    if (!WriteAtomic(witness, bytes, why)) {
        error_ = std::move(why);
        return false;
    }
    if (!WriteAtomic(path_, bytes, why)) {
        // Left ahead of the file, the last marks would later add ones that were never recorded.
        std::string ignored;
        std::error_code ec;
        if (last) WriteAtomic(witness, *last, ignored);
        else if (readable) std::filesystem::remove(witness, ec);
        error_ = std::move(why);
        return false;
    }
    if (migrated() && !migration_.containers && written == migration_.from) {
        std::printf("Character integrity: %d mark(s) the file had lost were restored from the last write\n", migration_.restored);
        migration_ = {};
    } else if (migrated()) {
        std::printf("Character integrity: store migrated from version %u to %u: %d character(s) and %d save(s) with only an old "
                    "unattributed cheat are eligible again, %d proven mark(s) kept, %d mark(s) restored from the last write\n",
                    migration_.from, written, migration_.recovered, migration_.containers, migration_.proven, migration_.restored);
        migration_ = {};
    }
    version_ = written;
    return true;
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

bool KeepMarksOfLostLineage(const std::filesystem::path& user_dir) {
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user_dir));
    const auto orphaned = [&] {
        std::vector<SaveKey> keys;
        for (const ScopedMark& mark : store.scoped())
            if (character_sync::PublishedId(mark.scope) && (mark.flags & (kIntegrityKnownBits | kIntegrityUnresolved)))
                keys.push_back(mark.save);
        return keys;
    };
    if (!store.Load()) return store.problem() != IntegrityUnknown::kReadFailure;
    if (orphaned().empty()) return true;
    const WriteLock lock(store.path());
    if (!lock.held() || !store.Load()) return false;
    for (const SaveKey& key : orphaned()) store.MarkScope(key, kSharedScope, kIntegrityUnresolved);
    if (!store.Save()) return false;
    std::puts("Character integrity: store marks name nobody without their character ledger; the characters of their saves read as unknown");
    return true;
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
                std::string id = ids.Canonical(save, character);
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

void LogNarrowed(const SaveKey& key, size_t candidates, bool changed = false) {
    std::printf("Character integrity: the unattributed cheat in %s/%s now covers only the %zu character(s) %s; "
                "characters created later are not affected\n", key.title_id.c_str(), key.save_dir.c_str(), candidates,
                changed ? "played since" : "it held");
}

// Marks earlier builds left under a game identity, which a later character can repeat.
std::vector<ScopedMark> LooseIdentityMarks(const CharacterIntegrityStore& store, std::string_view title_id) {
    std::vector<ScopedMark> marks;
    for (const ScopedMark& mark : store.scoped()) {
        if (mark.save.title_id == title_id && NativeScope(mark.scope) && (mark.flags & kIntegrityKnownBits) &&
            !(mark.flags & (kIntegrityUnattributed | kIntegrityAwaitingSave))) marks.push_back(mark);
    }
    return marks;
}

using net::Json;

template <typename Values>
bool Contains(const Values& values, std::string_view value) {
    return std::ranges::find(values, value) != std::ranges::end(values);
}

struct SavedCharacter {
    std::string id, digest;
    size_t slot = 0;
};
struct SavedState {
    std::vector<SavedCharacter> characters;
    std::array<uint32_t, kDataSlotCount> time{};
};

// A cheat the game gave to the character with this identity, and what was marked for it.
struct NamedCheat {
    std::string native;
    std::vector<AddedMark> marks;
};
// A cheat of a campaign that no save held yet. `scope` is a game identity, the shared scope, or empty when the character
// could not be told.
struct WaitingCheat {
    character_sync::Campaign campaign;
    std::string scope;
    uint32_t bits = 0;
};
struct PendingCheats {
    SavedState before;
    bool shared = false;
    std::vector<NamedCheat> named;
    std::vector<WaitingCheat> waiting;
    bool compares() const { return shared || !named.empty(); }
};
using PendingMap = std::map<std::string, PendingCheats>;

std::string PendingName(const SaveKey& key) { return key.title_id + '/' + key.save_dir; }

struct PendingFile {
    PendingMap saves;
    IntegrityUnknown problem = IntegrityUnknown::kNone; // kStoreUnreadable: damaged
    bool hidden() const { return problem == IntegrityUnknown::kReadFailure || problem == IntegrityUnknown::kNewerVersion; }
};

PendingFile ReadPending(const std::filesystem::path& user_dir) {
    PendingFile file;
    PendingMap& pending = file.saves;
    bool readable = true;
    const auto bytes = ReadAll(PendingIntegrityPath(user_dir), readable);
    if (!readable) file.problem = IntegrityUnknown::kReadFailure;
    if (!readable || !bytes) return file;
    const auto data = Json::parse(std::string(bytes->begin(), bytes->end()));
    const int64_t version = data && data->is_object() ? (*data)["version"].as_int() : 0;
    if (version != 1) {
        file.problem = version > 1 ? IntegrityUnknown::kNewerVersion : IntegrityUnknown::kStoreUnreadable;
        return file;
    }
    for (const auto& [name, stored] : (*data)["saves"].members()) {
        PendingCheats cheats;
        for (const Json& c : stored["characters"].items())
            cheats.before.characters.push_back({c["id"].as_string(), c["digest"].as_string(), size_t(c["slot"].as_int())});
        const auto& time = stored["time"].items();
        for (size_t i = 0; i < time.size() && i < kDataSlotCount; ++i) cheats.before.time[i] = uint32_t(time[i].as_int());
        cheats.shared = stored["shared"].as_bool();
        for (const Json& n : stored["named"].items()) {
            NamedCheat cheat{n["identity"].as_string(), {}};
            for (const auto& [id, bits] : n["marks"].members()) cheat.marks.emplace_back(id, uint32_t(bits.as_int()));
            cheats.named.push_back(std::move(cheat));
        }
        for (const Json& w : stored["waiting"].items())
            cheats.waiting.push_back({character_sync::ReadCampaign(w["campaign"]), w["scope"].as_string(),
                                      uint32_t(w["bits"].as_int()) & kIntegrityScopedBits});
        pending.emplace(name, std::move(cheats));
    }
    return file;
}

// The cheats of a file its caller, which holds the lock, may rewrite. nullopt when it holds some that cannot be read here.
std::optional<PendingMap> UsablePending(const std::filesystem::path& user_dir) {
    PendingFile file = ReadPending(user_dir);
    if (file.problem == IntegrityUnknown::kStoreUnreadable && !SetDamagedFileAside(PendingIntegrityPath(user_dir), "Character integrity"))
        return std::nullopt;
    if (!file.hidden()) return std::move(file.saves);
    std::printf("Character integrity: online_integrity_pending.json is left as it is: %s\n", IntegrityUnknownText(file.problem));
    return std::nullopt;
}

bool WritePending(const std::filesystem::path& user_dir, const PendingMap& pending) {
    const auto path = PendingIntegrityPath(user_dir);
    std::error_code ec;
    if (pending.empty()) return std::filesystem::remove(path, ec) || !ec;
    Json saves = Json::Object();
    for (const auto& [name, cheats] : pending) {
        Json characters = Json::Array(), time = Json::Array(), named = Json::Array();
        for (const SavedCharacter& c : cheats.before.characters) {
            Json character = Json::Object();
            character.set("id", c.id);
            character.set("digest", c.digest);
            character.set("slot", int64_t(c.slot));
            characters.push(std::move(character));
        }
        for (const uint32_t seconds : cheats.before.time) time.push(seconds);
        for (const NamedCheat& cheat : cheats.named) {
            Json marks = Json::Object();
            for (const auto& [id, bits] : cheat.marks) marks.set(id, bits);
            Json stored = Json::Object();
            stored.set("identity", cheat.native);
            stored.set("marks", std::move(marks));
            named.push(std::move(stored));
        }
        Json stored = Json::Object();
        stored.set("characters", std::move(characters));
        stored.set("time", std::move(time));
        stored.set("shared", cheats.shared);
        stored.set("named", std::move(named));
        if (!cheats.waiting.empty()) {
            Json waiting = Json::Array();
            for (const WaitingCheat& cheat : cheats.waiting) {
                Json entry = Json::Object();
                entry.set("campaign", character_sync::StoreCampaign(cheat.campaign));
                entry.set("scope", cheat.scope);
                entry.set("bits", cheat.bits);
                waiting.push(std::move(entry));
            }
            stored.set("waiting", std::move(waiting));
        }
        saves.set(name, std::move(stored));
    }
    Json data = Json::Object();
    data.set("version", 1);
    data.set("saves", std::move(saves));
    const std::string text = data.dump();
    std::string why;
    if (WriteAtomic(path, std::vector<uint8_t>(text.begin(), text.end()), why)) return true;
    std::printf("Character integrity: online_integrity_pending.json: %s\n", why.c_str());
    return false;
}

// nullopt when the container cannot be read, or when several local users have one of the same name.
std::optional<SavedState> StateOf(std::span<const DiscoveredSave> saves, const character_sync::CharacterIds& ids, const SaveKey& key) {
    constexpr size_t kGameRecordStart = 0xD0;
    if (!UnresolvedCandidates(saves, ids, key)) return std::nullopt;
    const auto holds = [&](const DiscoveredSave& save) { return save.title_id == key.title_id && save.dir_name == key.save_dir; };
    if (std::ranges::count_if(saves, holds) != 1) return std::nullopt;
    const DiscoveredSave& save = *std::ranges::find_if(saves, holds);
    const SaveModel& model = save.model;
    SavedState state;
    for (size_t slot = 0; slot < model.slots().size(); ++slot) {
        const DataSlotView& view = model.slots()[slot];
        const auto seconds = model.bytes().subspan(view.base_offset + kDataSlotPlayTimeOffset, 4);
        for (size_t i = 0; i < 4; ++i) state.time[slot] |= uint32_t(seconds[i]) << (8 * i);
        for (const CharacterView& character : view.characters) {
            if (!character.present || !CharacterScope(model, character)) continue;
            const auto record = model.bytes().subspan(character.record_offset + kGameRecordStart, kCharacterStride);
            const net::Digest digest = net::sha256(record.data(), record.size());
            state.characters.push_back({ids.Canonical(save, character), net::hex_encode(digest.data(), digest.size()), slot});
        }
    }
    return state;
}

// The characters of `now` whose record is new or was played since `before`. The game rewrites a byte of DATA slots nobody
// played, so a record only counts when its slot's play time moved too.
std::vector<std::string> ChangedSince(const SavedState& before, const SavedState& now, const character_sync::CharacterIds& ids) {
    std::vector<std::string> changed;
    for (const SavedCharacter& c : now.characters) {
        const uint32_t time = now.time[c.slot];
        const bool idle = time != 0 && time < kMaxPlayTime && time == before.time[c.slot];
        const bool untouched = std::ranges::any_of(before.characters, [&](const SavedCharacter& old) {
            return ids.CanonicalOf(old.id) == c.id && (old.digest == c.digest || (idle && old.slot == c.slot));
        });
        if (!untouched && !Contains(changed, c.id)) changed.push_back(c.id);
    }
    return changed;
}

// Keeps the state from before the first waiting cheat, so later ones are compared with it too.
void KeepPending(const std::filesystem::path& user_dir, const SaveKey& key, const SavedState& before, bool shared,
                 std::vector<NamedCheat> named) {
    const bool kept = WithCharacterFileLock(CharacterIntegrityStorePath(user_dir), [&] {
        std::optional<PendingMap> pending = UsablePending(user_dir);
        if (!pending) return false;
        PendingCheats& cheats = (*pending)[PendingName(key)];
        if (!cheats.compares()) cheats.before = before;
        cheats.shared |= shared;
        for (NamedCheat& cheat : named) {
            if (std::ranges::find(cheats.named, cheat.native, &NamedCheat::native) == cheats.named.end())
                cheats.named.push_back(std::move(cheat));
        }
        return WritePending(user_dir, *pending);
    });
    if (!kept) std::puts("Character integrity: the state before a cheat could not be kept; the next save settles it without that");
}

enum class Placed { kNowhere, kUncertain, kMarked };

// Gives a waiting cheat to what its campaign has saved since. `found` receives the characters it may have reached.
Placed PlaceWaiting(CharacterIntegrityStore& store, const SaveKey& key, const WaitingCheat& cheat,
                    const character_sync::CharacterIds& ids, std::vector<std::string>* found = nullptr) {
    const std::string_view native = NativeScope(cheat.scope) ? std::string_view(cheat.scope) : std::string_view();
    const character_sync::Located at = ids.Locate(key.title_id, key.save_dir, cheat.campaign, native, true);
    if (found) *found = at.characters;
    const bool saved = at.campaign == character_sync::Continuity::kSame && at.own;
    if (saved && cheat.scope == kSharedScope) {
        store.MarkScope(key, kSharedScope, cheat.bits & kIntegrityKnownBits);
        return Placed::kMarked;
    }
    if (!native.empty() && at.certain()) {
        store.MarkScope(key, at.characters.front(), cheat.bits);
        if (cheat.bits & kIntegrityUnresolved) store.MarkScope(key, kSharedScope, kIntegrityCheatUsed | kIntegrityUnattributed);
        return Placed::kMarked;
    }
    if (saved && cheat.scope.empty()) {
        for (const std::string& id : at.characters) store.MarkScope(key, id, kOneOfThese);
        store.MarkScope(key, kSharedScope, kIntegrityCheatUsed | kIntegrityUnattributed);
        return Placed::kMarked;
    }
    return at.characters.empty() ? Placed::kNowhere : Placed::kUncertain;
}

// `ended`: no game is playing the campaign any more, so what it did not save is gone.
void SettleWaiting(CharacterIntegrityStore& store, const SaveKey& key, std::vector<WaitingCheat>& waiting,
                   const character_sync::CharacterIds& ids, bool ended) {
    const std::optional<character_sync::Campaign> live = character_sync::LiveCampaign();
    std::erase_if(waiting, [&](WaitingCheat& cheat) {
        const bool playing = live && live->generation == cheat.campaign.generation;
        if (playing) cheat.campaign.data_slot = live->data_slot;
        std::vector<std::string> found;
        const Placed placed = PlaceWaiting(store, key, cheat, ids, &found);
        if (placed == Placed::kMarked) {
            std::printf("Character integrity: a cheat used before its character was saved is now recorded in %s/%s\n",
                        key.title_id.c_str(), key.save_dir.c_str());
            return true;
        }
        if (playing || (!ended && !live)) return false;
        if (placed == Placed::kUncertain && cheat.scope != kSharedScope) {
            for (const std::string& id : found) store.MarkScope(key, id, kOneOfThese);
            store.MarkScope(key, kSharedScope, kIntegrityCheatUsed | kIntegrityUnattributed);
            std::printf("Character integrity: a cheat may have reached %zu character(s) of %s/%s; they read as unknown\n",
                        found.size(), key.title_id.c_str(), key.save_dir.c_str());
        } else {
            std::printf("Character integrity: a cheat of a campaign %s/%s never saved was dropped; no saved character is affected\n",
                        key.title_id.c_str(), key.save_dir.c_str());
        }
        return true;
    });
}

// Nothing a New Game did can be told by a later read of the file alone, so the proof is kept before the cheat is reported
// as recorded.
bool KeepWaiting(const std::filesystem::path& user_dir, const SaveKey& key, std::vector<WaitingCheat> cheats) {
    return WithCharacterFileLock(CharacterIntegrityStorePath(user_dir), [&] {
        std::optional<PendingMap> pending = UsablePending(user_dir);
        if (!pending) return false;
        std::vector<WaitingCheat>& waiting = (*pending)[PendingName(key)].waiting;
        for (WaitingCheat& cheat : cheats) {
            const auto known = std::ranges::find_if(waiting, [&](const WaitingCheat& other) {
                return other.scope == cheat.scope && other.campaign.generation == cheat.campaign.generation;
            });
            if (known == waiting.end()) {
                waiting.push_back(std::move(cheat));
                continue;
            }
            known->bits |= cheat.bits;
            known->campaign.data_slot = cheat.campaign.data_slot;
            known->campaign.playthrough = std::move(cheat.campaign.playthrough);
        }
        return WritePending(user_dir, *pending);
    });
}

// True when the cheat is settled.
bool SettleNamed(CharacterIntegrityStore& store, const SaveKey& key, const NamedCheat& cheat, const std::vector<std::string>& changed,
                 const character_sync::CharacterIds& ids, bool ended) {
    const auto unmark = [&](const std::vector<std::string>& except) {
        for (const auto& [id, bits] : cheat.marks)
            if (!Contains(except, ids.CanonicalOf(id))) store.UnmarkScope(key, id, bits);
    };
    const bool certain = cheat.marks.size() == 1;
    if (certain && Contains(changed, ids.CanonicalOf(cheat.marks.front().first))) return true;
    std::vector<std::string> owners = ids.Candidates(key.title_id, key.save_dir, cheat.native);
    std::erase_if(owners, [&](const std::string& id) { return !Contains(changed, id); });
    if (owners.empty()) {
        if (ended && !certain) unmark({});
        return ended;
    }
    unmark(owners.size() == 1 ? std::vector<std::string>{} : owners);
    for (const std::string& id : owners) store.MarkScope(key, id, owners.size() == 1 ? kIntegrityCheatUsed : kIntegrityUnresolved);
    return true;
}

void SettleUnplaced(CharacterIntegrityStore& store, const SaveKey& key, const std::vector<std::string>& changed,
                    const character_sync::CharacterIds& ids, bool ended) {
    std::vector<std::string> waiting;
    for (const ScopedMark& mark : store.scoped())
        if (mark.save == key && NativeScope(mark.scope) && (mark.flags & kIntegrityAwaitingSave)) waiting.push_back(mark.scope);
    for (const std::string& native : waiting) {
        std::vector<std::string> owners = ids.Candidates(key.title_id, key.save_dir, native);
        if (std::ranges::any_of(owners, [&](const std::string& id) { return Contains(changed, id); }))
            std::erase_if(owners, [&](const std::string& id) { return !Contains(changed, id); });
        if (owners.empty() && !ended) continue;
        for (const std::string& id : owners) store.MarkScope(key, id, owners.size() == 1 ? kIntegrityCheatUsed : kIntegrityUnresolved);
        store.UnmarkScope(key, native, kIntegrityAwaitingSave);
        store.MarkScope(key, native, kIntegrityUnattributed);
    }
}

// `ended`: the game that used the cheats is gone, so what no saved character received was never saved.
bool SettlePending(const std::filesystem::path& user_dir, const SaveKey& key, bool ended) {
    if (!ValidSaveKey(key)) return false;
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user_dir));
    if (!store.Load()) return false;
    const bool waits = std::ranges::any_of(store.scoped(), [&](const ScopedMark& mark) {
        return mark.save == key && (mark.flags & kIntegrityAwaitingSave);
    });
    // The lineage is read after every save: a New Game is recognised while it is young.
    const auto saves = DiscoverSaves(user_dir, "");
    const character_sync::CharacterIds ids(user_dir, saves);
    const PendingFile kept_cheats = ReadPending(user_dir);
    if (!waits && kept_cheats.problem == IntegrityUnknown::kNone && !kept_cheats.saves.contains(PendingName(key))) return true;
    const std::optional<std::vector<std::string>> candidates = UnresolvedCandidates(saves, ids, key);
    if (!candidates) {
        std::printf("Character integrity: the unattributed cheat in %s/%s waits: the save or its character ids cannot be read\n",
                    key.title_id.c_str(), key.save_dir.c_str());
        return false;
    }
    const std::optional<SavedState> now = StateOf(saves, ids, key);
    std::optional<size_t> narrowed;
    bool compared = false;
    const bool settled = WithCharacterFileLock(store.path(), [&] {
        std::optional<PendingMap> pending = UsablePending(user_dir);
        if (!pending || !store.Load()) return false;
        const auto it = pending->find(PendingName(key));
        PendingCheats* kept = it == pending->end() ? nullptr : &it->second;
        PendingCheats* cheats = kept && kept->compares() ? kept : nullptr;
        const std::vector<std::string> changed = cheats && now ? ChangedSince(cheats->before, *now, ids) : *candidates;
        const std::vector<uint8_t> stored = store.Serialize();
        compared = cheats && cheats->shared;
        if (store.ScopeFlags(key, kSharedScope) & kIntegrityAwaitingSave) {
            if (compared && changed.empty()) {
                if (ended) {
                    store.UnmarkScope(key, kSharedScope, kIntegrityUnresolved | kIntegrityAwaitingSave);
                    store.MarkScope(key, kSharedScope, kIntegrityUnattributed);
                }
            } else if (compared || !ended) {
                const auto& reached = compared ? changed : *candidates;
                if (store.NarrowUnresolved(key, reached, true)) narrowed = reached.size();
            }
        }
        SettleUnplaced(store, key, changed, ids, ended);
        if (cheats) std::erase_if(cheats->named, [&](const NamedCheat& cheat) { return SettleNamed(store, key, cheat, changed, ids, ended); });
        if (kept) SettleWaiting(store, key, kept->waiting, ids, ended);
        if (store.Serialize() != stored && !store.Save()) return false;
        if (!kept) return true;
        kept->shared = kept->shared && (store.ScopeFlags(key, kSharedScope) & kIntegrityAwaitingSave);
        if (!kept->compares() && kept->waiting.empty()) pending->erase(it);
        return WritePending(user_dir, *pending);
    });
    if (settled && narrowed) LogNarrowed(key, *narrowed, compared);
    return settled;
}

} // namespace

std::optional<CharacterIntegrityStore> LoadCharacterIntegrity(const std::filesystem::path& user_dir, std::span<const DiscoveredSave> saves,
                                                std::string_view title_id, std::string* error, IntegrityUnknown* why) {
    const auto fail = [&](std::string text, IntegrityUnknown reason = IntegrityUnknown::kStoreUnreadable) -> std::optional<CharacterIntegrityStore> {
        if (error) *error = std::move(text);
        if (why) *why = reason;
        return std::nullopt;
    };
    if (title_id.empty()) return fail("no title");
    CharacterOverrideStore overrides(CharacterOverrideStorePath(user_dir));
    if (!overrides.Load()) return fail("character_overrides.dat: " + overrides.error());
    CharacterIntegrityStore store(CharacterIntegrityStorePath(user_dir));
    // The lineage file has its own lock, taken before this one as every other caller does.
    std::vector<std::pair<SaveKey, WaitingCheat>> waiting_cheats;
    const auto read_waiting = [&] {
        waiting_cheats.clear();
        const PendingFile kept = ReadPending(user_dir);
        for (const auto& [name, pending] : kept.saves) {
            const size_t slash = name.find('/');
            if (slash == std::string::npos || name.substr(0, slash) != title_id) continue;
            for (const WaitingCheat& cheat : pending.waiting)
                waiting_cheats.emplace_back(SaveKey{name.substr(0, slash), name.substr(slash + 1)}, cheat);
        }
        return kept.hidden() ? kept.problem : IntegrityUnknown::kNone;
    };
    constexpr char kPendingUnusable[] = "online_integrity_pending.json cannot be used";
    if (const IntegrityUnknown problem = read_waiting(); problem != IntegrityUnknown::kNone) return fail(kPendingUnusable, problem);
    const bool narrowable = store.Load() && (!NarrowableUnresolved(store, title_id).empty() ||
                                             !LooseIdentityMarks(store, title_id).empty() || !waiting_cheats.empty());
    const std::optional<character_sync::CharacterIds> ids = overrides.entries().empty() && !narrowable ? std::nullopt
        : std::optional<character_sync::CharacterIds>(std::in_place, user_dir, saves);
    // Reading needs no lock, as every write replaces the file whole, and the game's threads read here: they never wait.
    const WriteLock lock(store.path(), std::chrono::milliseconds::zero());
    for (int attempt = 0; attempt < kMarkAttempts; ++attempt) {
        // Before the store: a cheat settled in between is then in both, never in neither.
        if (const IntegrityUnknown problem = read_waiting(); problem != IntegrityUnknown::kNone) return fail(kPendingUnusable, problem);
        if (!store.Load()) return fail("online_integrity.dat: " + store.error(), store.problem());
        bool changed = store.migrated();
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
            if (edited.empty() && ids && !ids->ready()) continue;
            if (!store.MigrateSaveWide(key, edited)) continue;
            changed = true;
            if (attempt == 0 && edited.empty())
                std::printf("Character integrity: store mark of the whole save %s/%s names no character; its characters are eligible again\n",
                            key.title_id.c_str(), key.save_dir.c_str());
        }
        for (const SaveKey& key : ids ? NarrowableUnresolved(store, title_id) : std::vector<SaveKey>{}) {
            const std::optional<std::vector<std::string>> candidates = UnresolvedCandidates(saves, *ids, key);
            if (!candidates || !store.NarrowUnresolved(key, *candidates, false)) continue;
            if (attempt == 0) LogNarrowed(key, candidates->size());
            changed = true;
        }
        for (const ScopedMark& mark : ids ? LooseIdentityMarks(store, title_id) : std::vector<ScopedMark>{}) {
            if (!UnresolvedCandidates(saves, *ids, mark.save)) continue;
            const auto owners = ids->Candidates(mark.save.title_id, mark.save.save_dir, mark.scope);
            if (owners.size() > 1) continue;
            for (const std::string& id : owners) store.MarkScope(mark.save, id, mark.flags & kIntegrityKnownBits);
            store.MarkScope(mark.save, mark.scope, kIntegrityUnattributed);
            changed = true;
        }
        // A save the game wrote but has not settled yet already shows its cheats.
        if (ids && ids->ready()) {
            const std::vector<uint8_t> stored = store.Serialize();
            for (const auto& [key, cheat] : waiting_cheats) PlaceWaiting(store, key, cheat, *ids);
            changed |= store.Serialize() != stored;
        }
        // Without the lock the recorded evidence is still read, and written by the next caller that gets it.
        if (changed && lock.held() && !store.Save()) continue;
        // Only in this copy: where the cheat went is decided once its campaign is over.
        if (ids && ids->ready()) {
            for (const auto& [key, cheat] : waiting_cheats) {
                std::vector<std::string> possible;
                if (PlaceWaiting(store, key, cheat, *ids, &possible) != Placed::kUncertain || cheat.scope == kSharedScope) continue;
                for (const std::string& id : possible) store.MarkScope(key, id, kOneOfThese);
            }
        }
        return store;
    }
    return fail("online_integrity.dat could not be written: " + store.error(), IntegrityUnknown::kWriteFailure);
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

int ResultIntegrity(std::optional<int> character, int save) {
    return character ? *character : save == 0 ? 0 : -1;
}

const CharacterIntegrityReader::TitleStore& CharacterIntegrityReader::Title(const std::string& title_id) {
    const auto known = std::ranges::find(stores_, title_id, &TitleStore::title_id);
    if (known != stores_.end()) return *known;
    std::string error;
    TitleStore title{title_id, std::nullopt, IntegrityUnknown::kNone};
    title.store = LoadCharacterIntegrity(user_dir_, saves_, title_id, &error, &title.why);
    if (!title.store) errors_.push_back(title_id + ": " + error);
    stores_.push_back(std::move(title));
    return stores_.back();
}

const CharacterIntegrityStore* CharacterIntegrityReader::Store(const std::string& title_id) {
    const TitleStore& title = Title(title_id);
    return title.store ? &*title.store : nullptr;
}

int CharacterIntegrityReader::Scope(const SaveKey& key, std::string_view scope, IntegrityUnknown* why) {
    const TitleStore& title = Title(key.title_id);
    if (title.store) return title.store->ScopeIntegrity(key, scope, why);
    if (why) *why = title.why;
    return -1;
}

int CharacterIntegrityReader::Character(const SaveKey& reference, std::string_view id, IntegrityUnknown* why) {
    if (why) *why = IntegrityUnknown::kNone;
    const std::string canonical = ids_.ResolveCanonical(reference.title_id, reference.save_dir, id);
    if (canonical.empty()) {
        if (why) *why = IntegrityUnknown::kNoIdentity;
        return -1;
    }
    int merged = 0;
    IntegrityUnknown first_unknown = IntegrityUnknown::kNone;
    for (const DiscoveredSave& save : saves_) {
        IntegrityUnknown reason = IntegrityUnknown::kNone;
        const std::optional<int> flags = InSave(save, canonical, &reason);
        if (!flags) continue;
        if (*flags < 0 && first_unknown == IntegrityUnknown::kNone) first_unknown = reason;
        merged = MergeCharacterIntegrity(merged, *flags);
    }
    if (merged < 0 && why) *why = first_unknown;
    const std::string before = merged == 0 ? ids_.MayBe(canonical) : std::string();
    if (before.empty()) return merged;
    const std::vector<std::string> copies = ids_.Copies(before);
    const bool marked = std::ranges::any_of(saves_, [&](const DiscoveredSave& save) {
        const CharacterIntegrityStore* store = save.model.valid() ? Store(save.title_id) : nullptr;
        return store && store->ScopesIntegrity({save.title_id, save.dir_name}, copies) != 0;
    });
    if (!marked) return merged;
    if (why) *why = IntegrityUnknown::kOlderState;
    return -1;
}

std::vector<CharacterState> CharacterIntegrityReader::CharactersOf(const DiscoveredSave& save) {
    std::vector<CharacterState> states;
    if (!save.model.valid()) return states;
    for (const DataSlotView& slot : save.model.slots()) {
        for (const CharacterView& character : slot.characters) {
            if (!character.present) continue;
            CharacterState state{character.record_offset, ids_.Canonical(save, character)};
            if (state.id.empty()) state.why = IntegrityUnknown::kNoIdentity;
            else state.integrity = Character({save.title_id, save.dir_name}, state.id, &state.why);
            states.push_back(std::move(state));
        }
    }
    return states;
}

std::optional<int> CharacterIntegrityReader::InSave(const DiscoveredSave& save, const std::string& id, IntegrityUnknown* why) {
    if (!save.model.valid()) return std::nullopt;
    std::optional<std::string> native;
    bool held = false, legacy = false;
    for (const DataSlotView& slot : save.model.slots()) {
        for (const CharacterView& character : slot.characters) {
            if (!character.present || ids_.Canonical(save, character) != id) continue;
            held = true;
            legacy |= ids_.PermitsLegacy(save, character);
            if (!native) native = CharacterScope(save.model, character);
        }
    }
    if (!held) return std::nullopt;
    const CharacterIntegrityStore* store = Store(save.title_id);
    if (!store) {
        *why = Title(save.title_id).why;
        return -1;
    }
    const SaveKey key{save.title_id, save.dir_name};
    int flags = store->ScopesIntegrity(key, ids_.Copies(id), why);
    if (!native) return flags;
    std::vector<std::string> twins = ids_.Candidates(save.title_id, save.dir_name, *native);
    std::erase(twins, id);
    if (*why == IntegrityUnknown::kAmbiguousCheat && twins.empty() && OwnsAmbiguousCheat(save, *store, id)) {
        *why = IntegrityUnknown::kNone;
        flags = int(kIntegrityCheatUsed);
    }
    // A mark under the game identity names this character when no other one of the save shares it.
    IntegrityUnknown identity_why = IntegrityUnknown::kNone;
    int by_identity = store->ScopeIntegrity(key, *native, &identity_why);
    const uint32_t identity_flags = store->ScopeFlags(key, *native);
    if (!legacy && (identity_flags & kIntegrityUnattributed))
        by_identity = identity_flags & kIntegrityAwaitingSave ? int(kIntegrityCheatUsed) : 0;
    if (legacy) {
        flags = MergeCharacterIntegrity(flags, by_identity);
        if (flags < 0 && *why == IntegrityUnknown::kNone) *why = identity_why;
        return flags;
    }
    if (flags != 0) return flags;
    if (by_identity > 0 && twins.empty()) return by_identity;
    const bool marked_twin = std::ranges::any_of(twins, [&](const std::string& twin) {
        return !ids_.Independent(save, id, twin) && store->ScopesIntegrity(key, ids_.Copies(twin)) != 0;
    });
    if (by_identity <= 0 && !marked_twin) return flags;
    *why = IntegrityUnknown::kSharedIdentity;
    return -1;
}

bool CharacterIntegrityReader::OwnsAmbiguousCheat(const DiscoveredSave& save, const CharacterIntegrityStore& store,
                                                  const std::string& id) const {
    std::set<std::string> present;
    for (const DataSlotView& slot : save.model.slots())
        for (const CharacterView& character : slot.characters)
            if (character.present) present.insert(ids_.Canonical(save, character));
    int copies = 0;
    for (const ScopedMark& mark : store.scoped()) {
        const bool ambiguous = (mark.flags & kIntegrityUnresolved) && !(mark.flags & kIntegrityUnattributed);
        if (!ambiguous || mark.scope == kSharedScope || mark.save != SaveKey{save.title_id, save.dir_name}) continue;
        const std::string owner = ids_.CanonicalOf(mark.scope);
        // A marked character that is gone may have been the one the cheat reached.
        if (!present.contains(owner)) return false;
        copies += owner == id;
    }
    return copies > 1;
}

const char* IntegrityUnknownText(IntegrityUnknown why) {
    switch (why) {
    case IntegrityUnknown::kNone: return "not unknown";
    case IntegrityUnknown::kStoreUnreadable: return "integrity state unreadable";
    case IntegrityUnknown::kReadFailure: return "integrity state could not be read now";
    case IntegrityUnknown::kWriteFailure: return "integrity state could not be written now";
    case IntegrityUnknown::kNewerVersion: return "integrity state of a newer version";
    case IntegrityUnknown::kSaveWideMark: return "save-wide mark";
    case IntegrityUnknown::kUnresolvedCheat: return "unattributed cheat in the save";
    case IntegrityUnknown::kUnresolvedHistory: return "unattributed cheat in the save, kept for the characters it may have reached";
    case IntegrityUnknown::kAwaitingSave: return "unattributed cheat in the save until the game saves";
    case IntegrityUnknown::kAmbiguousCheat: return "cheat on a character with the same game identity";
    case IntegrityUnknown::kSharedIdentity: return "marked character with the same game identity";
    case IntegrityUnknown::kOlderState: return "possibly an earlier state of a marked character";
    case IntegrityUnknown::kNoIdentity: return "no character id";
    }
    return "unknown";
}

const char* IntegrityUnknownHelp(IntegrityUnknown why) {
    switch (why) {
    case IntegrityUnknown::kNone: return nullptr;
    case IntegrityUnknown::kStoreUnreadable:
    case IntegrityUnknown::kWriteFailure: return "Integrity file unavailable: the integrity data is damaged or could not be written.";
    case IntegrityUnknown::kReadFailure: return "Read failure: the integrity data could not be read. Try again.";
    case IntegrityUnknown::kNewerVersion: return "Incompatible version: the integrity data was written by a newer version of the launcher.";
    case IntegrityUnknown::kAwaitingSave:
    case IntegrityUnknown::kNoIdentity: return "Identity awaiting resolution: it is settled the next time the game saves.";
    case IntegrityUnknown::kSaveWideMark:
    case IntegrityUnknown::kUnresolvedCheat:
    case IntegrityUnknown::kUnresolvedHistory:
    case IntegrityUnknown::kAmbiguousCheat:
    case IntegrityUnknown::kSharedIdentity:
    case IntegrityUnknown::kOlderState: break;
    }
    return "Undetermined history: a cheat was recorded and this character may be the one that used it.";
}

std::vector<const char*> IntegrityUnknownHelps(std::span<const IntegrityUnknown> reasons) {
    std::vector<const char*> helps;
    for (const IntegrityUnknown why : reasons) {
        const char* help = IntegrityUnknownHelp(why);
        if (help && std::ranges::none_of(helps, [&](const char* known) { return std::string_view(known) == help; })) helps.push_back(help);
    }
    return helps;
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

// Marks of the whole save, from version 1, name no character: the saves they belong to are read to migrate them.
bool MigrateSaveWideMarks(const char* user_dir, const dcp::CharacterIntegrityStore& store) {
    std::set<std::string> titles;
    for (const auto& [key, flags] : store.entries()) titles.insert(key.title_id);
    if (titles.empty()) return true;
    const std::vector<dcp::DiscoveredSave> saves = dcp::DiscoverSaves(user_dir, "");
    bool migrated = true;
    for (const std::string& title : titles) {
        std::string error;
        if (dcp::LoadCharacterIntegrity(user_dir, saves, title, &error)) continue;
        std::printf("Character integrity: the save-wide marks of %s stay as they are: %s\n", title.c_str(), error.c_str());
        migrated = false;
    }
    return migrated;
}

// Every session logs what its store holds, so a bug report cut to its end still has it (incident_report.cpp).
void LogStore(const dcp::CharacterIntegrityStore& store) {
    std::string line;
    if (!store.error().empty()) {
        line = "Character integrity: store unavailable: " + store.error();
    } else {
        int proven = 0, recovered = 0, undetermined = 0, waiting = 0;
        for (const dcp::ScopedMark& mark : store.scoped()) {
            waiting += (mark.flags & dcp::kIntegrityAwaitingSave) != 0;
            if (mark.scope == dcp::kSharedScope) continue;
            if (mark.flags & dcp::kIntegrityKnownBits) ++proven;
            else if (mark.flags & dcp::kIntegrityUnresolved) ++undetermined;
            else if (mark.flags & dcp::kIntegrityRecovered) ++recovered;
        }
        line = "Character integrity: store version " + std::to_string(store.version()) + ": " + std::to_string(proven) + " proven, " +
               std::to_string(recovered) + " recovered, " + std::to_string(undetermined) + " undetermined, " +
               std::to_string(waiting) + " waiting";
    }
    static std::mutex lock;
    static std::string logged;
    const std::lock_guard guard(lock);
    if (line == logged) return;
    std::printf("%s\n", line.c_str());
    logged = line;
}

void LogUnknown(std::string_view character, dcp::IntegrityUnknown why) {
    static std::mutex lock;
    static std::map<std::string, dcp::IntegrityUnknown, std::less<>> logged;
    const std::lock_guard guard(lock);
    const auto [it, added] = logged.try_emplace(std::string(character), why);
    if (!added && it->second == why) return;
    it->second = why;
    std::printf("Character integrity: character %.9s reads as unknown: %s\n", it->first.c_str(), dcp::IntegrityUnknownText(why));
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
        std::vector<std::string> scopes, unplaced;
        std::vector<std::pair<std::string, std::vector<std::string>>> twins;
        std::vector<std::string> owners; // the game identity of each of `scopes`
        bool shared_named = false;
        for (int i = 0; i < count; ++i) {
            if (!names[i] || !dcp::ValidScope(names[i])) return 0;
            bool ambiguous = false;
            if (names[i] == dcp::kSharedScope) {
                shared_named = true;
            } else if (auto id = ids.ResolveCanonical(title_id, save_dir, names[i], &ambiguous); !id.empty()) {
                scopes.push_back(std::move(id));
                owners.emplace_back(names[i]);
            } else if (ambiguous) {
                twins.emplace_back(names[i], ids.Candidates(title_id, save_dir, names[i]));
            } else if (std::ranges::find(unplaced, names[i]) == unplaced.end()) {
                unplaced.emplace_back(names[i]);
            }
        }
        const dcp::SaveKey key{title_id, save_dir};
        const uint32_t known = bits & dcp::kIntegrityKnownBits;
        const std::array shared{std::string(dcp::kSharedScope)};
        const auto mark = [&](std::span<const std::string> marked, uint32_t marked_bits, std::vector<dcp::AddedMark>* added = nullptr) {
            return marked.empty() ||
                   dcp::MarkIntegrityScopes(user_dir, key, marked, marked_bits, nullptr, added) != dcp::MarkResult::kFailed;
        };
        // A cheat recorded only now, after the game saved, has no state from before it.
        const bool late = (bits & dcp::kIntegrityAwaitingSave) != 0;
        const auto before = late || (known & dcp::kIntegrityInventoryEditorUsed) ? std::nullopt : dcp::StateOf(saves, ids, key);
        std::vector<dcp::NamedCheat> named;
        const auto bits_of = [](const std::vector<dcp::AddedMark>& added, const std::string& id) {
            const auto it = std::ranges::find(added, id, &dcp::AddedMark::first);
            return it == added.end() ? 0u : it->second;
        };
        std::vector<dcp::AddedMark> added;
        // The container keeps the cheat either way; only the characters it may have reached read as unknown.
        for (const auto& [native, group] : twins) {
            std::printf("Character integrity: a cheat reached one of %zu characters with the same game identity in %s/%s; "
                        "they read as unknown\n", group.size(), title_id, save_dir);
            if (!mark(group, dcp::kIntegrityUnresolved, &added) || !mark(shared, known)) return 0;
            dcp::NamedCheat cheat{native, {}};
            for (const std::string& id : group) cheat.marks.emplace_back(id, bits_of(added, id));
            named.push_back(std::move(cheat));
        }
        // Not in the saved file yet (a new character, or a save being written): its game identity names it once it is.
        if (!unplaced.empty()) {
            std::printf("Character integrity: %zu character(s) of a cheat are not in the saved %s/%s yet; the cheat is kept under "
                        "their game identity\n", unplaced.size(), title_id, save_dir);
            if (!mark(unplaced, known | dcp::kIntegrityAwaitingSave)) return 0;
        }
        bool waits = false;
        if (shared_named) {
            constexpr uint32_t waiting = dcp::kIntegrityUnresolved | dcp::kIntegrityAwaitingSave;
            if (!mark(shared, bits & dcp::kIntegrityUnresolved ? known | waiting : known, &added)) return 0;
            waits = (bits_of(added, shared[0]) & waiting) == waiting;
        }
        if (!mark(scopes, known, &added)) return 0;
        // A New Game not saved yet can have the identity of the saved character it replaces.
        for (size_t i = 0; i < scopes.size(); ++i)
            if (dcp::NativeScope(owners[i])) named.push_back({owners[i], std::vector<dcp::AddedMark>{{scopes[i], bits_of(added, scopes[i])}}});
        if (before && (waits || !named.empty())) dcp::KeepPending(user_dir, key, *before, waits, std::move(named));
        return 1;
    });
}

extern "C" int dcp_live_campaign(char* generation, size_t size) {
    if (!generation || !size) return 0;
    generation[0] = 0;
    return CBoundary(__func__, 0, [&] {
        const std::string live = dcp::character_sync::LiveGeneration();
        std::snprintf(generation, size, "%s", live.c_str());
        return live.empty() ? 0 : 1;
    });
}

extern "C" int dcp_character_integrity_mark_in(const char* user_dir, const char* title_id, const char* save_dir,
                                               const char* generation, const char* const* names, int count, unsigned bits) {
    if (!user_dir || !title_id || !save_dir || !generation || count <= 0 || !names) return 0;
    return CBoundary(__func__, 0, [&] {
        const dcp::SaveKey key{title_id, save_dir};
        auto campaign = dcp::character_sync::KnownCampaign(generation);
        if (!campaign || !dcp::ValidSaveKey(key)) return 0;
        const auto saves = dcp::DiscoverSaves(user_dir, "");
        const dcp::character_sync::CharacterIds ids(user_dir, saves);
        if (!ids.ready()) return 0;
        ids.NoteSaved(title_id, save_dir, *campaign);
        const uint32_t known = bits & dcp::kIntegrityKnownBits;
        const bool unresolved = (bits & dcp::kIntegrityUnresolved) != 0;
        std::vector<std::string> cheated, possible;
        std::vector<dcp::WaitingCheat> waiting;
        bool shared = false;
        for (int i = 0; i < count; ++i) {
            if (!names[i] || !dcp::ValidScope(names[i])) return 0;
            const std::string scope = unresolved && names[i] == dcp::kSharedScope ? std::string() : std::string(names[i]);
            const dcp::character_sync::Located at =
                ids.Locate(title_id, save_dir, *campaign, dcp::NativeScope(scope) ? scope : std::string());
            const bool saved = at.campaign == dcp::character_sync::Continuity::kSame && at.own;
            if (saved && scope == dcp::kSharedScope) {
                shared = true;
            } else if (saved) {
                auto& marked = !unresolved && at.certain() && !scope.empty() ? cheated : possible;
                marked.insert(marked.end(), at.characters.begin(), at.characters.end());
            } else {
                waiting.push_back({*campaign, scope, unresolved && !scope.empty() ? dcp::kOneOfThese : known});
            }
        }
        const auto mark = [&](const std::vector<std::string>& scopes, uint32_t marked_bits) {
            return scopes.empty() || dcp::MarkIntegrityScopes(user_dir, key, scopes, marked_bits) != dcp::MarkResult::kFailed;
        };
        const std::vector<std::string> container{std::string(dcp::kSharedScope)};
        if (!mark(cheated, known) || !mark(possible, dcp::kOneOfThese)) return 0;
        if (shared && !mark(container, known)) return 0;
        if (!possible.empty() && !mark(container, known | dcp::kIntegrityUnattributed)) return 0;
        if (waiting.empty()) return 1;
        std::printf("Character integrity: a cheat of a campaign not saved yet waits for %s/%s to be saved\n", title_id, save_dir);
        return dcp::KeepWaiting(user_dir, key, std::move(waiting)) ? 1 : 0;
    });
}

extern "C" int dcp_character_integrity_same(const char* user_dir, const char* title_id, const char* save_dir, const char* scope,
                                            const char* character) {
    if (!user_dir || !title_id || !save_dir || !scope || !character) return -1;
    return CBoundary(__func__, -1, [&] {
        const auto saves = dcp::DiscoverSaves(user_dir, "");
        const dcp::character_sync::CharacterIds ids(user_dir, saves);
        if (!ids.ready()) return -1;
        bool ambiguous = false;
        const std::string marked = ids.ResolveCanonical(title_id, save_dir, scope, &ambiguous);
        const std::string wanted = ids.ResolveCanonical(title_id, save_dir, character);
        if (!ambiguous) return !marked.empty() && marked == wanted ? 1 : 0;
        const auto twins = ids.Candidates(title_id, save_dir, scope);
        return wanted.empty() || std::ranges::find(twins, wanted) != twins.end() ? -1 : 0;
    });
}

extern "C" int dcp_character_integrity_settle(const char* user_dir, const char* title_id, const char* save_dir) {
    if (!user_dir || !title_id || !save_dir) return 0;
    return CBoundary(__func__, 0, [&] { return dcp::SettlePending(user_dir, dcp::SaveKey{title_id, save_dir}, false) ? 1 : 0; });
}

extern "C" int dcp_character_integrity_recover(const char* user_dir) {
    if (!user_dir) return 0;
    return CBoundary(__func__, 0, [&] {
        dcp::CharacterIntegrityStore store(dcp::CharacterIntegrityStorePath(user_dir));
        if (store.Load() && store.migrated())
            dcp::WithCharacterFileLock(store.path(), [&] { return store.Load() && (!store.migrated() || store.Save()) && store.Load(); });
        bool settled = true;
        if (store.error().empty() && !store.entries().empty()) {
            settled = MigrateSaveWideMarks(user_dir, store);
            store.Load();
        }
        LogStore(store);
        if (!store.error().empty()) return 0;
        std::set<dcp::SaveKey> waiting;
        for (const dcp::ScopedMark& mark : store.scoped())
            if (mark.flags & dcp::kIntegrityAwaitingSave) waiting.insert(mark.save);
        const dcp::PendingFile kept = dcp::ReadPending(user_dir);
        if (kept.problem != dcp::IntegrityUnknown::kNone)
            settled = dcp::WithCharacterFileLock(store.path(), [&] { return dcp::UsablePending(user_dir).has_value(); }) && settled;
        for (const auto& [name, cheats] : kept.saves) {
            const size_t slash = name.find('/');
            if (slash != std::string::npos) waiting.insert({name.substr(0, slash), name.substr(slash + 1)});
        }
        if (waiting.empty()) {
            const auto saves = dcp::DiscoverSaves(user_dir, "");
            const dcp::character_sync::CharacterIds seen(user_dir, saves);
            return settled ? 1 : 0;
        }
        for (const dcp::SaveKey& key : waiting) settled = dcp::SettlePending(user_dir, key, true) && settled;
        return settled ? 1 : 0;
    });
}

extern "C" int dcp_character_integrity(const char* user_dir, const char* title_id, const char* save_dir,
                                            const char* character) {
    if (!user_dir || !title_id || !save_dir || !character || !dcp::ValidScope(character)) return -1;
    return CBoundary(__func__, -1, [&] {
        const std::vector<dcp::DiscoveredSave> saves = dcp::DiscoverSaves(user_dir, "");
        dcp::CharacterIntegrityReader reader(user_dir, saves);
        const dcp::SaveKey key{title_id, save_dir};
        const auto read = [&](std::string_view id) {
            dcp::IntegrityUnknown why = dcp::IntegrityUnknown::kNone;
            const int integrity = reader.Character(key, id, &why);
            if (integrity < 0) LogUnknown(id, why);
            return integrity;
        };
        const auto campaign = dcp::character_sync::LiveCampaign();
        if (!campaign || !dcp::NativeScope(character)) return read(character);
        const auto at = reader.Ids().Locate(title_id, save_dir, *campaign, character);
        if (at.certain()) return read(at.characters.front());
        const dcp::PendingFile kept = dcp::ReadPending(user_dir);
        if (kept.problem != dcp::IntegrityUnknown::kNone) {
            LogUnknown(character, kept.problem);
            return -1;
        }
        const auto held = kept.saves.find(dcp::PendingName(key));
        if (held == kept.saves.end()) return -1;
        for (const dcp::WaitingCheat& cheat : held->second.waiting)
            if (cheat.scope == character && cheat.campaign.generation == campaign->generation && (cheat.bits & dcp::kIntegrityKnownBits))
                return int(cheat.bits & dcp::kIntegrityKnownBits);
        return -1;
    });
}
