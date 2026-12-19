// The Leaderboards page's data: boards, filters and their requests to the lobby (leaderboards.* in docs/ONLINE.md), the
// answers parsed into plain rows, the local records, and the request cache. No ImGui here.
#pragma once

#include <cstdint>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <span>
#include <vector>

#include "combat_records.h"
#include "net/json.h"

namespace dcp::leaderboards {

enum class Tab { kPlayers, kCharacters, kTrophies, kCombat, kBossBattle, kCommunity, kMyRecords };
inline constexpr Tab kTabs[] = {Tab::kPlayers, Tab::kCharacters, Tab::kTrophies, Tab::kCombat, Tab::kBossBattle, Tab::kCommunity,
                                Tab::kMyRecords};
const char* TabLabel(Tab tab);
// The lobby's Leaderboards version a tab needs: Characters 4, Players and Trophies 3, the others 1.
int TabNeedsVersion(Tab tab);

enum class Board {
    kMostWins, kFastest, kMastery, kFightAllFastest, kFightAllClears, kFightAllProgress,
    kStagesCleared, kStagesPlayed, kHighestLevel, kTrophyHunters, kTrophyCollection, kGoldHeld, kCharacterLevel, kDamageTaken,
    kTotalDamage, kHighestHit, kEnemiesDefeated, kCriticalHits
};
// The shared collection first; the clean new unlocks are the competitive board.
inline constexpr Board kTrophyBoards[] = {Board::kTrophyCollection, Board::kTrophyHunters};
inline constexpr Board kPlayerBoards[] = {Board::kStagesCleared, Board::kStagesPlayed, Board::kHighestLevel, Board::kGoldHeld};
inline constexpr Board kCharacterBoards[] = {Board::kCharacterLevel};
// Healing Done has no board: the game restores HP on paths that do not say who healed.
inline constexpr Board kCombatBoards[] = {Board::kTotalDamage, Board::kHighestHit, Board::kEnemiesDefeated,
                                          Board::kCriticalHits, Board::kDamageTaken};
bool IsCombatBoard(Board board);
// The lobby's Leaderboards version a board needs (Gold Held and characters: 4).
int BoardNeedsVersion(Board board);
// A snapshot of the saves, not a history: All Time only.
bool BoardIsSnapshot(Board board);
// The character's own difficulty filter (Characters), not Boss Battle's.
bool BoardUsesDifficulty(Board board);
// Boss Battle's boards, the All 20 Bosses ones (the game's Fight All) last.
inline constexpr Board kBossBoards[] = {Board::kMostWins,        Board::kFastest,         Board::kMastery,
                                        Board::kFightAllFastest, Board::kFightAllClears, Board::kFightAllProgress};
const char* BoardWire(Board board);
const char* BoardLabel(Board board);
// One line for the board's tooltip.
const char* BoardHelp(Board board);
// Under "No ranked players yet.": how this board's first record is set.
const char* BoardEmptyHint(Board board);
// Time boards compare one difficulty and one play mode (and Fastest Boss Kill one boss); never "All".
bool BoardIsTimed(Board board);
bool BoardUsesBoss(Board board);
bool BoardNeedsBoss(Board board);
// Difficulty and play mode only mean something for Boss Battle; Trophy Hunters has no class either.
bool BoardUsesBossFilters(Board board);
bool BoardUsesClass(Board board);

struct Choice {
    const char* wire;
    const char* label;
};
inline constexpr int kBosses = 20;
inline constexpr Choice kPeriods[] = {{"all", "All Time"}, {"month", "This Month"}, {"week", "This Week"}};
// The class filter, alphabetical; ClassIndex gives the game's order.
inline constexpr Choice kClasses[] = {{"all", "All Classes"}, {"amazon", "Amazon"}, {"dwarf", "Dwarf"}, {"elf", "Elf"},
                                      {"fighter", "Fighter"}, {"sorceress", "Sorceress"}, {"wizard", "Wizard"}};
inline constexpr Choice kDifficulties[] = {{"all", "All Difficulties"}, {"normal", "Normal"}, {"hard", "Hard"},
                                           {"infernal", "Infernal"},     {"ultimate", "Ultimate"}};
inline constexpr Choice kModes[] = {{"all", "All Modes"}, {"solo", "Solo"}, {"solo_npc", "Solo with NPCs"},
                                    {"local_coop", "Local Co-op"}, {"online_coop", "Online Co-op"}};
inline constexpr Choice kScopes[] = {{"global", "Global"}, {"friends", "Friends"}};
// Boss Battle's encounter order and ids (src/boss_battle.c); the names are the game's English ones.
inline constexpr Choice kBossChoices[] = {
    {"all", "All Bosses"},       {"harpy", "Harpy"},           {"wyvern", "Wyvern"},       {"doom_beetle", "Doom Beetle"},
    {"golem", "Golem"},          {"gazer", "Gazer"},           {"pirates", "Pirates"},     {"minotaur", "Minotaur"},
    {"vampire", "Vampire"},      {"warlock", "Warlock"},       {"medusa", "Medusa"},       {"wraith", "Wraith"},
    {"killer_rabbit", "Killer Rabbit"}, {"kraken", "Kraken"},  {"cyclops", "Cyclops"},     {"chimera", "Chimera"},
    {"gargoyle_gate", "Gargoyle Gate"}, {"red_dragon", "Red Dragon"}, {"arch_demon", "Arch Demon"},
    {"ancient_dragon", "Ancient Dragon"}, {"demon_king", "Demon Lord"}};
static_assert(std::size(kBossChoices) == kBosses + 1);

// Indexes into the lists above.
struct Filters {
    int period = 0;
    int klass = 0;
    int difficulty = 0;
    int mode = 0;
    int scope = 0;
    int boss = 0;
    bool operator==(const Filters&) const = default;
};
// What `board` can compare: a time board gets a difficulty, a mode (and a boss) instead of "All"; filters a board does
// not use go back to "All".
Filters Normalize(Board board, Filters filters);
// The leaderboards.rankings body; `page` is 0-based, `np` the trophy set (Trophy Hunters), `search` a name or "".
net::Json RankingsBody(Board board, const Filters& filters, int page, std::string_view np = {}, std::string_view search = {});
std::string RankingsKey(Board board, const Filters& filters, int page, std::string_view np = {}, std::string_view search = {});

const char* WireLabel(const Choice* list, size_t count, std::string_view wire);
const char* ClassLabel(std::string_view wire);
int ClassIndex(std::string_view wire); // 0 Fighter .. 5 Wizard, -1 none
const char* DifficultyLabel(std::string_view wire);
const char* ModeLabel(std::string_view wire);
const char* BossLabel(std::string_view wire);

enum class Column { kRank, kPlayer, kClass, kLevel, kWins, kTime, kDate, kBosses, kProgress, kClears, kCount, kTrophyGrades,
                    kCompletion, kFavorite, kCharacter, kDifficulty, kGold, kCombat };
// A class column only where a row stands for one class: a class filter, or a result's own class.
std::vector<Column> ColumnsFor(Board board, const Filters& filters);
// The footer's noun for `count` rows: "ranked player(s)", or "ranked character(s)" on Characters.
const char* RankedNoun(Board board, int64_t count);
const char* ColumnLabel(Column column, Board board);

struct RankRow {
    int rank = 0;
    std::string name;
    bool me = false, friend_ = false;
    std::string klass; // "" for a row of several classes
    int level = 0;
    int64_t wins = 0, ms = -1, at = 0, count = 0;
    int bosses = 0, clears = 0, progress = 0;
    int platinum = 0, gold = 0, silver = 0, bronze = 0, total = 0;
    std::optional<double> completion;
    std::string favorite;   // the player's most played class; "" when not known
    std::string character;  // Characters: the in-game name
    std::string difficulty; // Characters: the character's difficulty, "" when unknown
    int64_t amount = 0;     // Gold Held
    std::optional<int64_t> combat; // a Combat board's metric, exact to 64 bits
};
struct RankPage {
    int64_t total = 0;
    int page = 0, pages = 1;
    std::optional<int> my_rank, my_page;
    std::vector<RankRow> rows;
    int64_t updated = 0;
    bool search = false;
};
std::optional<RankPage> ParseRankPage(const net::Json& body);

// Show Me: the board asks for the page the lobby says holds the player's best row, then scrolls to that row once, when the
// answer for exactly that request is on screen. Another filter, page or search drops the request, so a late answer for an
// older request can never move the view.
class ShowMe {
public:
    static constexpr int kNone = -1;
    static constexpr int kNotRanked = -2;
    void Request(std::string target_key) { target_ = std::move(target_key); }
    bool pending() const { return !target_.empty(); }
    // Every frame with the key the board shows.
    void Follow(const std::string& shown_key);
    // The row to scroll to when `fresh` is the target's own answer (the first row of the player: their best one),
    // kNotRanked when that answer has none, kNone while it is not there yet; the request ends with any but kNone.
    int Take(const std::string& key, const std::optional<RankPage>& fresh);

private:
    std::string target_;
};

enum class Medal { kNone, kGold, kSilver, kBronze };
Medal MedalOf(int rank);

// One snapshot for every count the page shows twice (the header and Community): a value the lobby could not give is
// empty and shows a dash, never zero.
struct Summary {
    std::optional<int64_t> online_players, boss_parties, ranked_boss_wins, ranked_players, stages_cleared, trophies_earned,
        clean_trophy_unlocks, ranked_characters;
};
Summary ParseSummary(const net::Json& body);

struct NamedCount {
    std::string id;
    int64_t count = 0;
};
struct HardBoss {
    std::string boss;
    double win_rate = 0;
    int64_t sample = 0;
};
struct Community {
    int64_t since = 0;
    int64_t hardest_min_sample = 0;
    int64_t active_parties = 0, players_in_boss_battle = 0, waiting_for_players = 0, parties_created = 0;
    int64_t boss_players = 0, attempts = 0, individual_wins = 0, online_fights_won = 0, fight_all_clears = 0;
    std::optional<double> win_rate;
    std::vector<NamedCount> most_defeated, most_played, ranked_classes, difficulties;
    std::vector<HardBoss> hardest;
    // Format 4: characters that exist in synced saves, and stages played, per class; never mixed.
    bool has_classes = false;
    std::vector<NamedCount> class_characters, class_stages;
    int64_t total_characters = 0, ranked_characters = 0;
    std::string most_played_class;
    // Capability 5: the clean, public combat totals.
    std::optional<int64_t> combat_damage, combat_kills, combat_crits;
};
std::optional<Community> ParseCommunity(const net::Json& body);

// A class breakdown as shares of its own total, most first: "41%", "<1%".
struct ClassShare {
    std::string klass; // wire id
    int64_t count = 0;
    std::string share;
};
std::vector<ClassShare> ClassShares(const std::vector<NamedCount>& counts);

// Grades as the trophy list numbers them: 1 Platinum, 2 Gold, 3 Silver, 4 Bronze; 0 unknown.
int GradeOf(std::string_view wire);
struct TrophyStat {
    int trophy = 0;
    int grade = 0;
    int64_t players = 0;
    std::optional<double> rate;
    int64_t ranked_unlocks = 0;
};
struct TrophyStats {
    int64_t participants = 0, platinum_players = 0, hunters = 0, since = 0, trophy_count = 0;
    std::optional<double> average_completion;
    std::vector<TrophyStat> trophies; // most earned first
};
std::optional<TrophyStats> ParseTrophyStats(const net::Json& body);
// The rarest earned trophies (at least one earner, never one every collection holds), rarest first; empty while the
// earned trophies do not differ in popularity (not enough data yet).
std::vector<TrophyStat> Rarest(const TrophyStats& stats, size_t count);

// Why results did not rank, or ranked without their time, in the words the page shows.
struct Note {
    std::string id;
    int64_t count = 0;
};
const char* NoteLabel(std::string_view id);
bool NoteIsTimeOnly(std::string_view id);

struct RankedBoss {
    std::string boss;
    int64_t wins = 0, ms = -1, at = 0;
    std::string klass, difficulty, mode;
};
struct MyCharacter {
    std::string name, klass, difficulty;
    int level = 0;
    std::optional<int> integrity;   // the character's own at the last sync; empty when unknown
    std::optional<int> ranked_level; // the level it ranks with: reached while the character was clean
};
struct CombatCharacter {
    std::string id; // the game's character identity, as Characters syncs it
    std::string name, klass;
    combat::Totals totals{}; // nullopt: no record of that metric, which is not 0
    std::optional<int> integrity; // this character's own (local records only); empty when unknown
    const char* unknown = nullptr; // why it is unknown, drawn through Tr
};
struct MyRecords {
    std::string name;
    std::string favorite;
    bool has_gold = false;
    int64_t gold = 0;
    std::optional<int> gold_integrity;
    std::optional<int64_t> gold_rank;
    std::vector<MyCharacter> characters;
    std::vector<CombatCharacter> combat;
    int64_t wins = 0, mastery = 0, bosses_total = kBosses;
    std::optional<std::string> best_boss;
    int64_t best_boss_ms = -1;
    int64_t fight_all_clears = 0, fight_all_best_ms = -1, fight_all_best_progress = 0;
    std::optional<int64_t> global_rank, friends_rank;
    int64_t stages_played = 0, stages_cleared = 0, best_level = 0;
    std::optional<int64_t> players_rank;
    std::vector<std::string> classes; // most played first
    bool participating = true;
    bool has_trophies = false;
    int64_t trophies_total = 0, trophy_grades[4] = {}; // clean unlocks: platinum, gold, silver, bronze
    std::optional<int64_t> trophies_rank;
    bool has_collection = false;
    int64_t collection_count = 0, collection_total = 0, collection_grades[4] = {};
    std::optional<int64_t> collection_rank;
    int64_t pending = 0;
    std::vector<Note> notes; // only the ones that happened
    std::vector<RankedBoss> bosses;
};
std::optional<MyRecords> ParseMyRecords(const net::Json& body);

// Integrity as every page shows it: green when clean, red when it can never rank, grey when it could not be read. A
// character's is its own; shared resources (Gold Held) have theirs. No account or save has one.
enum class IntegrityTone { kClean, kIneligible, kUnknown };
enum class IntegrityScope { kCharacter, kShared };
struct IntegrityInfo {
    const char* label;
    const char* detail;
    const char* count; // the label after a count of characters
    IntegrityTone tone;
};
IntegrityInfo DescribeIntegrity(std::optional<int> integrity, IntegrityScope scope = IntegrityScope::kCharacter);
const char* IntegrityLabel(std::optional<int> integrity);
// How many characters have each integrity, in a fixed order (clean first), only the ones present. -1 is unknown.
struct IntegrityCount {
    IntegrityInfo info;
    int count = 0;
};
std::vector<IntegrityCount> CountCharacterIntegrity(std::span<const int> integrities);

// boss_battle.dat (src/boss_battle_record.h): every Boss Battle result on this PC, cheats included.
struct LocalBoss {
    std::string boss;
    unsigned attempts = 0, wins = 0, deaths = 0, quits = 0;
    uint32_t best_ms = 0;          // 0: no timed win
    std::string best_character;    // "Name (Class)" of the best time
};
struct LocalRecords {
    std::vector<LocalBoss> bosses; // the 20 bosses in encounter order
    unsigned wins = 0, mastery = 0, runs = 0, clears = 0, best_progress = 0;
    uint32_t best_clear_ms = 0;
    bool found = false;
};
LocalRecords ParseLocalRecords(std::string_view text);
LocalRecords ReadLocalRecords(const std::filesystem::path& user_dir);

// "1:23.45", "1:02:03.40"; "--" for no time.
std::string FormatTime(int64_t ms);
// "2026-11-28" in UTC.
std::string FormatDate(int64_t unix_ms);
std::string FormatPercent(double fraction);
// At most `max_chars` characters of UTF-8 `text`, never cut inside one; "..." when shortened.
std::string Ellipsize(std::string_view text, size_t max_chars);

// Answers kept by request key. One request is in flight at a time, so fast tab and filter changes queue nothing: the
// page asks for whatever it shows once the slot is free, and an answer only ever fills its own key, so a late Boss
// Battle answer can never show on Trophies. A request without an answer fails after kTimeoutSeconds; a late answer
// still lands in its key.
class AnswerCache {
public:
    static constexpr double kTtlSeconds = 60.0;
    static constexpr double kTimeoutSeconds = 15.0;
    static constexpr double kRetrySeconds = 10.0;
    static constexpr double kManualGapSeconds = 3.0;
    static constexpr size_t kMaxKeys = 48;

    enum class Failure { kNone, kTransient, kLimited, kRefused, kUnsupported };
    struct Entry {
        std::optional<net::Json> body;
        std::string error; // the lobby's code of the last failure, "" after a success
        Failure failure = Failure::kNone;
        double fetched_at = -1e9, started_at = -1e9, retry_at = -1e9;
        int retries = 0;
        bool loading = false;
    };
    static Failure Classify(const std::string& code);

    bool Due(const std::string& key, double now) const;
    bool Busy() const { return in_flight_ != nullptr; }
    void Begin(const std::string& key, double now);
    void Answer(const std::string& key, const net::Json& body, double now);
    // `retry_ms` is the lobby's own wait for a `limit` answer, 0 otherwise.
    void Fail(const std::string& key, const std::string& code, double now, int64_t retry_ms = 0);
    // Fails the request in flight once it has waited kTimeoutSeconds.
    void Expire(double now);
    // Retry after a failure: due at once.
    void Retry(const std::string& key);
    // Refresh: every key is due again, unless one was fetched a moment ago.
    bool Refresh(double now);
    const Entry* Find(const std::string& key) const;
    void Clear();
    std::optional<double> last_success() const { return last_success_; }

private:
    void Trim();
    std::map<std::string, Entry> entries_;
    const std::string* in_flight_ = nullptr;
    std::optional<double> last_success_;
    double refreshed_at_ = -1e9;
};

} // namespace dcp::leaderboards
