// The player's characters and Gold Held for the Leaderboards (docs/ONLINE.md, Characters): read from the saves with the
// Editor's own SaveModel and the character integrity store, sent as the compact `leaderboards.characters` body. Never the
// save, inventory, equipment or a path.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "net/json.h"

namespace dcp {

struct DiscoveredSave;
struct CharacterView;
enum class IntegrityUnknown; // character_integrity.h

inline constexpr std::chrono::milliseconds kCharacterFileWait{1500};

namespace character_sync {

inline constexpr int kFormat = 2;
inline constexpr size_t kMaxCharacters = 64;
inline constexpr char kSentFile[] = "leaderboards_character_sync.txt";
// The native id: the game's identity block and the class, hashed. It is a character's storage key inside its own save
// container (integrity marks); the block is a fixed console address, a count and the DATA slot the character was created
// in, so characters of different containers can share it.
std::optional<std::string> IdentityOf(std::span<const uint8_t, 18> bytes, int klass);
bool PublishedId(std::string_view id);
const char* ClassWire(int klass);

// A copy's id and the character it is a copy of.
using CopyMap = std::map<std::string, std::string, std::less<>>;

// The AI companions name a playthrough: a New Game draws 28 of them at random and numbers characters from 1 again, so its
// first player character repeats the identity of the one it replaces.
struct Playthrough {
    uint32_t created = 0;
    std::map<std::string, std::string> companions; // creation number and console, to the companion's class and name
};
enum class Continuity { kUnknown, kSame, kDifferent };

// A campaign as the running game holds it, which no save may hold yet.
struct Campaign {
    std::string generation; // 32 hex, new whenever a New Game or a load starts
    int data_slot = -1;     // the DATA slot the game saves it to; -1 when unknown
    uint32_t play_time = 0;
    Playthrough playthrough;
    std::set<std::string> players;                    // native ids
    std::vector<std::pair<uint32_t, uint32_t>> saved; // each saved DATA slot's count and play time when a cheat or total was kept
};
// The game's working play data: one DATA slot without its file header.
inline constexpr size_t kLivePlayDataSize = 0xAF8D4;
// Without a generation; nullopt when the data holds no campaign.
std::optional<Campaign> CampaignOf(std::span<const uint8_t> play_data, int data_slot);
net::Json StoreCampaign(const Campaign& campaign);
Campaign ReadCampaign(const net::Json& stored);

// The campaign this process is playing. One frame of it; true when another campaign, or another run of the same one, began.
bool ObserveLiveCampaign(std::span<const uint8_t> play_data, int data_slot);
void MoveLiveCampaign(int data_slot);
void LeaveLiveCampaign();
std::optional<Campaign> LiveCampaign();
std::string LiveGeneration(); // empty when no campaign is known
uint32_t LivePlayTime();
// The live campaign or one of the last few this process played.
std::optional<Campaign> KnownCampaign(std::string_view generation);

// Where a container holds a campaign.
struct Located {
    Continuity campaign = Continuity::kDifferent;
    std::vector<std::string> characters; // canonical ids found there
    bool own = false;                    // they are in the DATA slot the campaign is saved to
    bool certain() const { return campaign == Continuity::kSame && own && characters.size() == 1; }
};

class CharacterIds {
public:
    CharacterIds(const std::filesystem::path& user_dir, std::span<const DiscoveredSave> saves);
    // This record's own id: looks and stat overrides belong to it.
    std::string Published(const DiscoveredSave& save, const CharacterView& character) const;
    // The id every confirmed copy of the character shares: integrity, the Leaderboards and Combat Statistics use it.
    std::string Canonical(const DiscoveredSave& save, const CharacterView& character) const;
    std::string CanonicalOf(std::string_view id) const;
    // The canonical id and every copy's own id.
    std::vector<std::string> Copies(std::string_view canonical) const;
    const CopyMap& CopiesMap() const { return copies_; }
    bool PermitsLegacy(const DiscoveredSave& save, const CharacterView& character) const;
    std::string Resolve(std::string_view title, std::string_view directory, std::string_view native,
                        bool* ambiguous = nullptr) const;
    std::string ResolveCanonical(std::string_view title, std::string_view directory, std::string_view native,
                                 bool* ambiguous = nullptr) const;
    // The canonical id of every character of the container that carries this native id.
    std::vector<std::string> Candidates(std::string_view title, std::string_view directory, std::string_view native) const;
    // Two characters of the save that share a native id but belong to different playthroughs, or to two DATA slots of one
    // that were each played on and numbered a new character alike.
    bool Independent(const DiscoveredSave& save, std::string_view a, std::string_view b) const;
    // The character with this native id in the campaign's own DATA slot, or every character there for an empty id.
    // `saved_since`: only in a DATA slot written after the campaign was kept.
    Located Locate(std::string_view title, std::string_view directory, const Campaign& campaign, std::string_view native,
                   bool saved_since = false) const;
    void NoteSaved(std::string_view title, std::string_view directory, Campaign& campaign) const;
    // The character this one may be an earlier state of, when an older save and a New Game cannot be told apart.
    std::string MayBe(std::string_view canonical) const;
    bool ready() const { return ready_; }
private:
    struct Entry {
        std::string origin, title_id, save_dir, native, id;
        size_t offset;
        bool legacy;
    };
    struct Container {
        std::string origin, title_id, save_dir;
        std::vector<Playthrough> slots;
        std::vector<std::pair<uint32_t, uint32_t>> clocks;
    };
    Continuity Relate(const Campaign& campaign, const Container& container, size_t slot) const;
    std::vector<Entry> entries_;
    std::vector<Container> containers_;
    CopyMap copies_, doubts_;
    std::set<std::tuple<std::string, size_t, size_t>> independent_; // origin and two DATA slots
    std::set<std::tuple<std::string, size_t, size_t>> apart_;       // origin and two record offsets
    bool ready_ = false;
};

// The character the running game presents by its native id, in the saves as they are now.
struct RuntimeIdentity {
    std::string id; // canonical; empty when it cannot be told
    bool ambiguous = false;
};
// While this process plays a campaign, only a character that campaign saved is named.
RuntimeIdentity ResolveRuntimeIdentity(const std::filesystem::path& user_dir, std::string_view title, std::string_view directory,
                                       std::string_view native);

// Records a replacement before the selected save is written. If the write fails, the old bytes still select their IDs.
bool PrepareReplacement(const std::filesystem::path& user_dir, const DiscoveredSave& before,
                        std::span<const uint8_t> after, bool continuation = false);
std::filesystem::path UserRootOfSave(const std::filesystem::path& save0);

struct Character {
    std::string id;
    std::string name;
    int klass = 0;      // the game's class id
    int level = 0;      // as displayed
    int difficulty = 0; // as stored
    int integrity = -1; // over every copy of the character (MergeCharacterIntegrity); -1 unknown
    IntegrityUnknown unknown{}; // why it is -1; filled by ReadSnapshot
};
struct Snapshot {
    std::vector<Character> characters;
    std::optional<uint32_t> gold;
    int gold_integrity = -1;
    // False when a Pro save could not be read (one the game may be writing): such a snapshot is never sent, since it
    // would drop that save's characters.
    bool complete = true;
    CopyMap copies;
};

// The integrity of one scope of a save container: a character id or the shared scope; -1 when unknown.
using IntegrityOf = std::function<int(std::string_view title_id, std::string_view save_dir, std::string_view scope)>;

// Every identifiable character once, its furthest copy with the integrity of all copies; Gold Held is the largest balance
// among the DATA slots with clean gold that hold a character, else the largest of any save with its flags.
Snapshot SnapshotOf(std::span<const DiscoveredSave> saves, const IntegrityOf& integrity_of, const CharacterIds& ids);
// SnapshotOf over the saves under user_dir and the integrity store there.
Snapshot ReadSnapshot(const std::filesystem::path& user_dir);

net::Json BodyOf(const Snapshot& snapshot);
// Changes whenever the body would.
std::string Signature(const net::Json& body);

// What was last accepted, per account, so an unchanged snapshot is never sent again.
std::string ReadSent(const std::filesystem::path& user_dir, const std::string& account);
bool WriteSent(const std::filesystem::path& user_dir, const std::string& account, const std::string& signature);

// The sizes and times of the save files and the integrity file, so a periodic check reads them again only after a change.
std::string SavesStamp(const std::filesystem::path& user_dir);

} // namespace character_sync
} // namespace dcp
