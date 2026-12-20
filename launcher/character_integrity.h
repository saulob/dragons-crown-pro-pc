// Character integrity (docs/ONLINE.md, Character integrity): which characters of a SAVE0.DAT container, and its shared
// resources, had gameplay cheats or gameplay Editor changes. Kept in user/online_integrity.dat; a mark is never cleared.
#pragma once

#include <functional>

#include "character_sync.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "hp_override.h"
#include "save_data.h"
#include "save_discovery.h"

namespace dcp {

// false without running `work` when another process or thread keeps the lock for longer than `wait`.
bool WithCharacterFileLock(const std::filesystem::path& file, const std::function<bool()>& work,
                           std::chrono::milliseconds wait = kCharacterFileWait);
// Moves a damaged file to <file>.bad[n], so writing a new one loses nothing. false when it could not be moved.
bool SetDamagedFileAside(const std::filesystem::path& file, const char* feature);

inline constexpr uint32_t kIntegrityCheatUsed = 1u << 0;
inline constexpr uint32_t kIntegrityInventoryEditorUsed = 1u << 1;
inline constexpr uint32_t kIntegrityKnownBits = kIntegrityCheatUsed | kIntegrityInventoryEditorUsed;
// Only in a scoped mark: kept from a save-wide or unresolved mark whose character could not be told. Alone it makes no
// character unclean; with kIntegrityUnresolved on a character it is a narrowed unresolved cheat.
inline constexpr uint32_t kIntegrityUnattributed = 1u << 2;
// On the shared scope: a cheat whose character could not be found; every character of the container reads as unknown
// until it has marks of its own. On a character: a cheat that one of the characters sharing its game identity received;
// that character reads as unknown until it has marks of its own (file version 3).
inline constexpr uint32_t kIntegrityUnresolved = 1u << 3;
// On the shared scope, with kIntegrityUnresolved: the cheat may have reached a character the game had not saved yet, so
// the mark is narrowed only after the game writes the save. On a game identity: the cheat of a character the save did not
// hold yet; without this bit kIntegrityUnattributed there is history no later character inherits (file version 4).
inline constexpr uint32_t kIntegrityAwaitingSave = 1u << 4;
// History, never a mark: an unattributed cheat from a file older than version 5 named this character among all the
// container held, so it is eligible again; on the shared scope, the container had one.
inline constexpr uint32_t kIntegrityRecovered = 1u << 5;
inline constexpr uint32_t kIntegrityScopedBits =
    kIntegrityKnownBits | kIntegrityUnattributed | kIntegrityUnresolved | kIntegrityAwaitingSave | kIntegrityRecovered;
// The scope of save-wide resources (gold, storage, shared progress); every other scope is a character id (32 hex).
inline constexpr std::string_view kSharedScope = "shared";

// One save container: the title id and the savedata directory holding SAVE0.DAT.
struct SaveKey {
    std::string title_id;
    std::string save_dir;
    bool operator==(const SaveKey&) const = default;
    auto operator<=>(const SaveKey&) const = default;
};

bool ValidSaveKey(const SaveKey& key);
bool ValidScope(std::string_view scope);

// Why a character's integrity reads as unknown (-1).
enum class IntegrityUnknown {
    kNone,
    kStoreUnreadable,   // online_integrity.dat or character_overrides.dat is damaged
    kReadFailure,       // online_integrity.dat could not be read now
    kWriteFailure,      // online_integrity.dat has marks to record that cannot be written now
    kNewerVersion,      // online_integrity.dat was written by a newer build
    kSaveWideMark,      // a save-wide mark no character evidence explains
    kUnresolvedCheat,   // a cheat in the container whose character could not be found
    kUnresolvedHistory, // such a cheat, kept for each character the container held when it was narrowed
    kAwaitingSave,      // such a cheat, until the game writes the save
    kAmbiguousCheat,    // a cheat one of the characters sharing this game identity received
    kSharedIdentity,    // another character with the same game identity has marks
    kOlderState,        // possibly an earlier state of a marked character: an old save and a New Game look alike
    kNoIdentity,        // no published id for the character
};
const char* IntegrityUnknownText(IntegrityUnknown why);
// The storage failed, so a later read can answer.
constexpr bool IsTemporary(IntegrityUnknown why) { return why == IntegrityUnknown::kReadFailure || why == IntegrityUnknown::kWriteFailure; }
// The same for the player, in English and drawn through Tr; nullptr for kNone.
const char* IntegrityUnknownHelp(IntegrityUnknown why);
// Each different help once, in the order found.
std::vector<const char*> IntegrityUnknownHelps(std::span<const IntegrityUnknown> reasons);

struct ScopedMark {
    SaveKey save;
    std::string scope;
    uint32_t flags = 0;
    bool operator==(const ScopedMark&) const = default;
};

// user/online_integrity.dat. Written atomically; an unreadable or newer file is never overwritten. A save-wide mark
// (`Mark`) is the version 1 record and a scoped mark makes the file version 2. An unresolved, awaiting or recovered mark
// makes it version 5, read as unknown by older builds. Reading a file of versions 1 to 4 recovers the characters an
// unattributed cheat named without proof. A write that upgrades such a file first keeps it as
// online_integrity.dat.v<version>.bak (.v<version>.<n>.bak when that name holds another file) and fails without touching
// the file when it cannot. Every write also leaves online_integrity.dat.last, the marks as last written: an older file put
// back by hand, or a missing one, gets those marks added back. A damaged or newer main file stays unknown.
class CharacterIntegrityStore {
public:
    explicit CharacterIntegrityStore(std::filesystem::path path) : path_(std::move(path)) {}
    bool Load();
    bool Save() const;
    const std::filesystem::path& path() const { return path_; }
    std::filesystem::path WitnessPath() const;
    const std::string& error() const { return error_; }
    // Why the last Load or Parse failed.
    IntegrityUnknown problem() const { return problem_; }
    // The version of the file that was read; 0 without one.
    uint32_t version() const { return version_; }
    // What was read has a recovery or restored marks that are not written yet.
    bool migrated() const { return migration_.from != 0; }

    // Every cheat and Editor bit of the container, whatever its scope: the account's hello.
    uint32_t Flags(const SaveKey& key) const;
    uint32_t TitleFlags(std::string_view title_id) const;
    // Adds bits; nothing removes them.
    void Mark(const SaveKey& key, uint32_t bits);
    void MarkScope(const SaveKey& key, std::string_view scope, uint32_t bits);
    // Only for undoing a mark this process just added (an Editor Apply that failed).
    void UnmarkScope(const SaveKey& key, std::string_view scope, uint32_t bits);
    uint32_t ScopeFlags(const SaveKey& key, std::string_view scope) const;
    // A character's or the shared scope's integrity in this container as the Leaderboards read it: 0 clean, the bits it
    // carries, or -1 when it cannot be told (a save-wide mark not migrated yet, an unresolved cheat).
    int ScopeIntegrity(const SaveKey& key, std::string_view scope, IntegrityUnknown* why = nullptr) const;
    // The same for one character whose copies keep marks under several ids.
    int ScopesIntegrity(const SaveKey& key, std::span<const std::string> scopes, IntegrityUnknown* why = nullptr) const;
    // Turns a save-wide mark, which no build writes any more, into scoped ones: the characters with evidence are edited;
    // the shared scope keeps the old bits with kIntegrityUnattributed; every other character is clean, also when there is
    // no evidence at all (kIntegrityRecovered). false when nothing changed.
    bool MigrateSaveWide(const SaveKey& key, std::span<const std::string> edited);
    // Moves the shared scope's unresolved cheat onto `candidates`, every character the container holds, so characters
    // created later are not reached. An awaiting mark moves only once `saved`. false when nothing changed.
    bool NarrowUnresolved(const SaveKey& key, std::span<const std::string> candidates, bool saved);
    const std::vector<std::pair<SaveKey, uint32_t>>& entries() const { return entries_; }
    const std::vector<ScopedMark>& scoped() const { return scoped_; }

    std::vector<uint8_t> Serialize() const;
    bool Parse(std::span<const uint8_t> bytes);

private:
    struct Migration {
        uint32_t from = 0; // the version read; 0 when there is nothing to write
        int containers = 0, recovered = 0, proven = 0, restored = 0;
    };
    static Migration RecoverHistory(uint32_t version, std::vector<ScopedMark>& marks);
    bool Read(std::span<const uint8_t> bytes, bool recover);
    bool MergeWitness(const std::optional<std::vector<uint8_t>>& stored);
    bool KeepOriginal() const;
    uint32_t SerializedVersion() const;
    uint32_t SaveWideFlags(const SaveKey& key) const;

    std::filesystem::path path_;
    mutable uint32_t version_ = 0;
    IntegrityUnknown problem_ = IntegrityUnknown::kNone;
    mutable Migration migration_;
    std::vector<std::pair<SaveKey, uint32_t>> entries_;
    std::vector<ScopedMark> scoped_;
    mutable std::string error_;
};

std::filesystem::path CharacterIntegrityStorePath(const std::filesystem::path& user_dir);
// The cheats waiting for the game's next save, with the state each container's save had before them.
std::filesystem::path PendingIntegrityPath(const std::filesystem::path& user_dir);

enum class MarkResult { kAlreadySet, kMarked, kFailed };

// Reads the file again, adds the bits and writes it back, so marks another process wrote are kept.
MarkResult MarkSaveIntegrity(const std::filesystem::path& user_dir, const SaveKey& key, uint32_t bits,
                             std::string* error = nullptr);

// A scope and the bits a mark added to it.
using AddedMark = std::pair<std::string, uint32_t>;

// Marks every scope, re-reading the file first as MarkSaveIntegrity does. `added` receives the bits that were new.
MarkResult MarkIntegrityScopes(const std::filesystem::path& user_dir, const SaveKey& key, std::span<const std::string> scopes,
                               uint32_t bits, std::string* error = nullptr, std::vector<AddedMark>* added = nullptr);

// Takes back exactly what MarkIntegrityScopes added, keeping every mark written since by anyone else.
bool UnmarkIntegrityScopes(const std::filesystem::path& user_dir, const SaveKey& key, std::span<const AddedMark> added);

// For a new lineage ledger: marks under the ids of one that is gone name nobody, so every character their containers hold
// reads as unknown instead of clean. false when that could not be recorded.
bool KeepMarksOfLostLineage(const std::filesystem::path& user_dir);

// A present character's id: the game's own identity block and the class, hashed as the Leaderboards sync it.
std::optional<std::string> CharacterScope(const SaveModel& model, const CharacterView& character);

// The scopes a persisted Editor change touches: each present character whose record changed anywhere except its names
// and native colour, and `kSharedScope` for any other change outside the CRC. Empty for a cosmetic change.
using EditIdentity = std::function<std::string(const CharacterView&)>;
std::vector<std::string> GameplayEditScopes(const SaveModel& before, const SaveModel& after,
                                           const EditIdentity& identity = {});

// The characters of this valid save that character_overrides.dat holds a stat override for (same slot, class and
// identity), as scopes.
std::vector<std::string> OverrideEvidenceScopes(const CharacterOverrideStore& overrides, const DiscoveredSave& save,
                                               const character_sync::CharacterIds* ids = nullptr);

// The store with character_overrides.dat's evidence recorded per character and every save-wide mark of these saves
// migrated (MigrateSaveWide). nullopt when the state cannot be read; `error` then says why.
std::optional<CharacterIntegrityStore> LoadCharacterIntegrity(const std::filesystem::path& user_dir, std::span<const DiscoveredSave> saves,
                                                std::string_view title_id, std::string* error = nullptr,
                                                IntegrityUnknown* why = nullptr);

// The flags of one container (save_dir given) or of every container of the title (save_dir empty), after recording what
// character_overrides.dat proves. nullopt when the state cannot be read, which is never clean.
std::optional<uint32_t> SaveIntegrityFlags(const std::filesystem::path& user_dir, std::span<const DiscoveredSave> saves,
                                           std::string_view title_id, std::string_view save_dir);

// SaveIntegrityFlags over the saves found under user_dir, as the hello's integrity_flags: -1 when unknown.
int SessionIntegrityFlags(const std::filesystem::path& user_dir, std::string_view title_id, std::string_view save_dir);

// One character's integrity over its copies (other DATA slots, or containers holding the same characters): the marks of all
// copies, so evidence in one is never hidden by another; -1 only when a copy cannot be told and none has marks.
int MergeCharacterIntegrity(int a, int b);

// The integrity of a result whose character may not be known yet: a save with no marks proves it clean, but another
// character's marks never stand for it.
int ResultIntegrity(std::optional<int> character, int save);

// Every character `key`'s container holds, by canonical id: nullopt when the container cannot be read or a character has
// no id, so an unresolved cheat is never narrowed past a character it may have reached.
std::optional<std::vector<std::string>> UnresolvedCandidates(std::span<const DiscoveredSave> saves,
                                                             const character_sync::CharacterIds& ids, const SaveKey& key);

struct CharacterState {
    size_t record_offset = 0;
    std::string id; // canonical; empty when the character has none
    int integrity = -1;
    IntegrityUnknown why = IntegrityUnknown::kNone;
};

// The one place a character's integrity is decided: the Editor, the Saves and Online pages, the Leaderboards and the
// running game all read it here. Reads each title's store once, migrated as LoadCharacterIntegrity does.
class CharacterIntegrityReader {
public:
    CharacterIntegrityReader(std::filesystem::path user_dir, std::span<const DiscoveredSave> saves)
        : user_dir_(std::move(user_dir)), saves_(saves), ids_(user_dir_, saves_) {}
    int Scope(const SaveKey& key, std::string_view scope, IntegrityUnknown* why = nullptr);
    // By native id or the id of any copy.
    int Character(const SaveKey& reference, std::string_view id, IntegrityUnknown* why = nullptr);
    // Every present character record of the save; the copies of one character repeat its id and integrity.
    std::vector<CharacterState> CharactersOf(const DiscoveredSave& save);
    const character_sync::CharacterIds& Ids() const { return ids_; }
    // "<title>: <reason>" for each title whose integrity state could not be read.
    const std::vector<std::string>& StoreErrors() const { return errors_; }

private:
    struct TitleStore {
        std::string title_id;
        std::optional<CharacterIntegrityStore> store;
        IntegrityUnknown why = IntegrityUnknown::kNone;
    };
    const TitleStore& Title(const std::string& title_id);
    const CharacterIntegrityStore* Store(const std::string& title_id);
    // The character's integrity in one container; nullopt when the container does not hold it.
    std::optional<int> InSave(const DiscoveredSave& save, const std::string& id, IntegrityUnknown* why);
    // A cheat recorded on every character sharing one game identity, all of them now known to be copies of this one.
    bool OwnsAmbiguousCheat(const DiscoveredSave& save, const CharacterIntegrityStore& store, const std::string& id) const;

    std::filesystem::path user_dir_;
    std::span<const DiscoveredSave> saves_;
    character_sync::CharacterIds ids_;
    std::vector<TitleStore> stores_;
    std::vector<std::string> errors_;
};

// One compact log line: the characters per integrity state, why the unknown ones are unknown, and unreadable stores.
std::string DescribeCharacterIntegrity(std::span<const character_sync::Character> characters,
                                       std::span<const IntegrityUnknown> unknown_reasons,
                                       std::span<const std::string> store_errors);

} // namespace dcp

// For the runtime. The flags (0 to 3), or -1 when unknown; a NULL or empty save_dir means every container of the title.
extern "C" int dcp_session_integrity_flags(const char* user_dir, const char* title_id, const char* save_dir);
// Marks each scope (a 32 hex character id or "shared"). 1 when the bits are recorded.
extern "C" int dcp_character_integrity_mark(const char* user_dir, const char* title_id, const char* save_dir,
                                              const char* const* scopes, int count, unsigned bits);
// The campaign this process plays, as a token; 0 when none is known.
extern "C" int dcp_live_campaign(char* generation, size_t size);
// The same marks for what that campaign did: a character it has saved is marked at once, and anything no save holds yet
// waits for the save that does, so a New Game never marks the character it replaces.
extern "C" int dcp_character_integrity_mark_in(const char* user_dir, const char* title_id, const char* save_dir,
                                               const char* generation, const char* const* scopes, int count, unsigned bits);
// 1 when `scope`, a mark's game identity, is `character` (native or published id) in this container, 0 when it is not, -1
// when it can be it or that cannot be told.
extern "C" int dcp_character_integrity_same(const char* user_dir, const char* title_id, const char* save_dir, const char* scope,
                                            const char* character);
// After the game wrote this container's save: gives its waiting cheats to the characters that changed since they were
// used, or to all of them when the state before is not known; the cheats of a campaign go to what it just saved. 0 when
// that failed.
extern "C" int dcp_character_integrity_settle(const char* user_dir, const char* title_id, const char* save_dir);
// Before the game starts: writes an older file's recovery, then settles what the last session left waiting. A cheat no
// saved character received is dropped from the characters and kept by the container. 0 when a container could not be
// settled.
extern "C" int dcp_character_integrity_recover(const char* user_dir);
// One character's integrity over all its copies (CharacterIntegrityReader::Character), by its native or published id: 0 to
// 3, or -1 when unknown. title_id and save_dir name the mounted container, which must be readable.
extern "C" int dcp_character_integrity(const char* user_dir, const char* title_id, const char* save_dir,
                                            const char* character);
