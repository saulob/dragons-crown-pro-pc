// The player's characters and Gold Held for the Leaderboards (docs/ONLINE.md, Characters): read from the saves with the
// Editor's own SaveModel and the save integrity store, sent as the compact `leaderboards.characters` body. Never the save,
// inventory, equipment or a path.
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

struct Character {
    std::string id; // 32 hex: the game's own character identity and class, hashed
    std::string name;
    int klass = 0;      // the game's class id
    int level = 0;      // as displayed
    int difficulty = 0; // as stored
    int integrity = -1; // its save container's flags; -1 unknown
};
struct Snapshot {
    std::vector<Character> characters;
    std::optional<uint32_t> gold;
    int gold_integrity = -1;
    // False when a Pro save could not be read (one the game may be writing): such a snapshot is never sent, since it
    // would drop that save's characters.
    bool complete = true;
};

// Flags of one save container (title id, save folder); nullopt when unknown.
using IntegrityOf = std::function<std::optional<uint32_t>(std::string_view title_id, std::string_view save_dir)>;

// Every identifiable character once, the best clean copy first (else the highest level); Gold Held is the largest balance
// among the clean saves' DATA slots that hold a character, else the largest of any save with its flags.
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
