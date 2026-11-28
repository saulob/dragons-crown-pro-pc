// The player's trophy collection for the Leaderboards (docs/ONLINE.md, Trophies): what this PC holds of the installed game's
// trophy set, as the compact `leaderboards.collection` body. IDs, grades when the list is readable, and unlock times; never
// the Trophy Key, the trophy files or a save.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "net/json.h"

namespace dcp {

struct TrophyPageContent;

namespace trophy_sync {

inline constexpr int kFormat = 1;
inline constexpr int kMaxTrophies = 128;
// Dragon's Crown Pro's trophy count, used when the list cannot be read (no Trophy Key): the IDs are still known.
inline constexpr int kGameTrophies = 49;
inline constexpr char kSentFile[] = "leaderboards_trophy_sync.txt";

struct Collection {
    std::string np_comm_id;
    int total = 0;
    std::vector<std::pair<int, int64_t>> unlocks; // id, unix seconds (0 unknown)
    std::vector<std::pair<int, int>> grades;      // id, 1 Platinum .. 4 Bronze
};

std::optional<Collection> CollectionOf(const TrophyPageContent& content);
// Nothing for a collection the lobby would refuse: no set, a bad total or an id past it.
std::optional<net::Json> BodyOf(const Collection& collection);
std::string MaskHex(const std::vector<int>& ids);
// Changes whenever the body would.
std::string Signature(const net::Json& body);

// What was last accepted, per account, so an unchanged collection is never sent again.
std::string ReadSent(const std::filesystem::path& user_dir, const std::string& account);
bool WriteSent(const std::filesystem::path& user_dir, const std::string& account, const std::string& signature);

} // namespace trophy_sync
} // namespace dcp
