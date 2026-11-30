// The player's characters and Gold Held for the Leaderboards (docs/ONLINE.md, Characters): read from the saves with the
// Editor's own SaveModel and the character integrity store, sent as the compact `leaderboards.characters` body. Never the
// save, inventory, equipment or a path.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "net/json.h"

namespace dcp {

struct DiscoveredSave;

namespace character_sync {

inline constexpr int kFormat = 1;
inline constexpr size_t kMaxCharacters = 64;
inline constexpr char kSentFile[] = "leaderboards_character_sync.txt";
// The native id: the game's identity block and the class, hashed. It is a character's storage key inside its own save
// container (integrity marks); the block is a fixed console address and a per-save count, so characters of different
// containers can share it.
std::optional<std::string> IdentityOf(std::span<const uint8_t, 18> bytes, int klass);
const char* ClassWire(int klass);

// True when two containers hold the same set of characters (the game's identity and class, the name): a save copy or an
// import. Identities alone repeat across containers, so only this roster makes two records one character.
bool SameCharacters(const DiscoveredSave& a, const DiscoveredSave& b);

// The id the account publishes a character by. A native id is unique only inside one container: a character in another
// container is the same one only across containers that hold the same characters. Other characters sharing the native
// id get ids of their own, and the native id stays with the name that sorts first, so its earlier records keep their
// owner.
class CharacterIds {
public:
    explicit CharacterIds(std::span<const DiscoveredSave> saves);
    // The id of the character at that container; the container is part of the key, so two independent characters that
    // share a native id and a name still get one id each.
    std::string Published(std::string_view title_id, std::string_view save_dir, const std::string& native,
                         const std::string& name) const;
    // For a caller that names no container: the one id this native id and name have, else the id that keeps the native
    // id, else the first.
    std::string Published(const std::string& native, const std::string& name) const;

private:
    struct Entry {
        std::string title_id, save_dir, native, name, id;
    };
    std::vector<Entry> entries_;
};

struct Character {
    std::string id; // 32 hex: the published id (CharacterIds)
    std::string name;
    int klass = 0;      // the game's class id
    int level = 0;      // as displayed
    int difficulty = 0; // as stored
    int integrity = -1; // over every copy of the character (MergeCharacterIntegrity); -1 unknown
};
struct Snapshot {
    std::vector<Character> characters;
    std::optional<uint32_t> gold;
    int gold_integrity = -1;
    // False when a Pro save could not be read (one the game may be writing): such a snapshot is never sent, since it
    // would drop that save's characters.
    bool complete = true;
};

// The integrity of one scope of a save container: a character id or the shared scope; -1 when unknown.
using IntegrityOf = std::function<int(std::string_view title_id, std::string_view save_dir, std::string_view scope)>;

// Every identifiable character once, its furthest copy with the integrity of all copies; Gold Held is the largest balance
// among the DATA slots with clean gold that hold a character, else the largest of any save with its flags.
Snapshot SnapshotOf(std::span<const DiscoveredSave> saves, const IntegrityOf& integrity_of);
// SnapshotOf over the saves under user_dir and the integrity store there.
Snapshot ReadSnapshot(const std::filesystem::path& user_dir);

net::Json BodyOf(const Snapshot& snapshot);
// Changes whenever the body would.
std::string Signature(const net::Json& body);

// What was last accepted, per account, so an unchanged snapshot is never sent again.
std::string ReadSent(const std::filesystem::path& user_dir, const std::string& account);
bool WriteSent(const std::filesystem::path& user_dir, const std::string& account, const std::string& signature);

// The save files' sizes and times, so a periodic check reads the saves again only after the game wrote them.
std::string SavesStamp(const std::filesystem::path& user_dir);

} // namespace character_sync
} // namespace dcp
