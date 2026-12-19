// The Leaderboards page's data without a window or a network: boards and filters, request bodies, answers, the request
// cache, the trophy collection body, and the rules that keep participation tied to Online Play.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <span>
#include <sstream>
#include <string>

#include <cmath>

#include "boss_trace.h"
#include "character_sync.h"
#include "character_integrity.h"
#include "combat_records.h"
#include "combat_remote.h"
#include "leaderboard_model.h"
#include "localization/ui_text.h"
#include "page_icons.h"
#include "online_client.h"
#include "online_settings.h"
#include "save_data.h"
#include "settings.h"
#include "save_discovery.h"
#include "save_edit.h"
#include "options.h"
#include "trg/settings.h"
#include "trophy_content.h"
#include "trophy_sync.h"

namespace fs = std::filesystem;
using namespace dcp::leaderboards;
using dcp::net::Json;

namespace {

int failures = 0;
#define CHECK(cond)                                             \
    do {                                                        \
        if (!(cond)) {                                          \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond); \
            ++failures;                                         \
        }                                                       \
    } while (0)

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

Json Parse(const char* text) {
    return Json::parse(text).value_or(Json());
}

// Only a folder this run created under the system temp folder, with this suite's prefix, is ever deleted.
class TempDir {
public:
    TempDir() {
        const fs::path base = fs::weakly_canonical(fs::temp_directory_path());
        path_ = base / ("dcp-leaderboard-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path_);
    }
    ~TempDir() {
        const fs::path base = fs::weakly_canonical(fs::temp_directory_path());
        const fs::path real = fs::weakly_canonical(path_);
        if (real.parent_path() == base && real.filename().string().rfind("dcp-leaderboard-tests-", 0) == 0) fs::remove_all(real);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

void TestNavigation() {
    using dcp::PageId;
    using dcp::kPageOrder;
    int online = -1, leaderboards = -1;
    for (size_t i = 0; i < std::size(kPageOrder); ++i) {
        if (kPageOrder[i] == PageId::kOnline) online = int(i);
        if (kPageOrder[i] == PageId::kLeaderboards) leaderboards = int(i);
    }
    CHECK(online >= 0 && leaderboards == online + 1);
    CHECK(kTabs[0] == Tab::kPlayers && std::string(TabLabel(kTabs[1])) == "Characters" && std::string(TabLabel(kTabs[2])) == "Trophies");
    CHECK(kTabs[3] == Tab::kCombat && std::string(TabLabel(kTabs[4])) == "Boss Battle" && std::string(TabLabel(kTabs[5])) == "Community");
    CHECK(std::size(kTabs) == 7 && std::string(TabLabel(kTabs[6])) == "My Records");
    CHECK(TabNeedsVersion(Tab::kPlayers) == 3 && TabNeedsVersion(Tab::kTrophies) == 3 && TabNeedsVersion(Tab::kBossBattle) == 1);
    CHECK(TabNeedsVersion(Tab::kCharacters) == 4 && TabNeedsVersion(Tab::kCommunity) == 1 && TabNeedsVersion(Tab::kMyRecords) == 1);
    // Gold Held sits with the Players boards but needs format 4; the older Players boards still work on a format 3 lobby.
    CHECK(kPlayerBoards[3] == Board::kGoldHeld && BoardNeedsVersion(Board::kGoldHeld) == 4 &&
          BoardNeedsVersion(Board::kStagesCleared) == 3 && BoardNeedsVersion(Board::kMostWins) == 1);
    CHECK(kCharacterBoards[0] == Board::kCharacterLevel && BoardNeedsVersion(Board::kCharacterLevel) == 4);
    CHECK(std::string(BoardLabel(Board::kGoldHeld)) == "Gold Held" && std::string(BoardHelp(Board::kGoldHeld)).find("not the gold earned") !=
                                                                          std::string::npos);
    CHECK(dcp::OnlineClient::kLeaderboardsFormat == 6 && TabNeedsVersion(Tab::kCombat) == 5);
    CHECK(std::size(kCombatBoards) == 5 && kCombatBoards[0] == Board::kTotalDamage && kCombatBoards[1] == Board::kHighestHit);
    CHECK(kCombatBoards[2] == Board::kEnemiesDefeated && kCombatBoards[3] == Board::kCriticalHits &&
          kCombatBoards[4] == Board::kDamageTaken);
    for (const Board board : kCombatBoards) {
        CHECK(BoardNeedsVersion(board) == 5 && IsCombatBoard(board) && BoardUsesClass(board) && !BoardIsSnapshot(board));
        CHECK(ColumnsFor(board, {}).back() == Column::kCombat && std::string(ColumnLabel(Column::kCombat, board)) == BoardLabel(board));
    }
    CHECK(!IsCombatBoard(Board::kCharacterLevel));
    // Fight All lives inside Boss Battle as All 20 Bosses.
    CHECK(std::string(BoardLabel(Board::kFightAllClears)).rfind("All 20 Bosses", 0) == 0);
    CHECK(std::string(BoardHelp(Board::kFightAllClears)).find("Fight All") != std::string::npos);
    CHECK(kBossBoards[3] == Board::kFightAllFastest && std::size(kBossBoards) == 6);
    CHECK(kTrophyBoards[0] == Board::kTrophyCollection && std::string(BoardLabel(Board::kTrophyCollection)) == "Top Trophy Hunters");
    CHECK(std::string(BoardLabel(Board::kTrophyHunters)) == "Clean Trophy Unlocks");
}

void TestFilters() {
    Filters any;
    const Filters fastest = Normalize(Board::kFastest, any);
    CHECK(fastest.difficulty == 1 && fastest.mode == 1 && fastest.boss == 1);
    Filters boss_filters = any;
    boss_filters.difficulty = 2;
    boss_filters.mode = 3;
    boss_filters.boss = 4;
    const Filters players = Normalize(Board::kStagesCleared, boss_filters);
    CHECK(players.difficulty == 0 && players.mode == 0 && players.boss == 0);
    Filters elf = any;
    elf.klass = 3;
    CHECK(Normalize(Board::kTrophyCollection, elf).klass == 0 && Normalize(Board::kHighestLevel, elf).klass == 3);

    const Json body = RankingsBody(Board::kFastest, any, 2);
    CHECK(body["board"].as_string() == "fastest" && body["boss"].as_string() == "harpy" && body["page"].as_int() == 2);
    CHECK(body["difficulty"].as_string() == "normal" && body["mode"].as_string() == "solo" && body["period"].as_string() == "all");
    const Json stages = RankingsBody(Board::kStagesCleared, elf, 0);
    CHECK(stages["class"].as_string() == "elf" && !stages.has("difficulty") && !stages.has("mode") && !stages.has("boss"));
    const Json hunters = RankingsBody(Board::kTrophyCollection, any, 0, "NPWR03852_00");
    CHECK(hunters["np"].as_string() == "NPWR03852_00" && !hunters.has("class"));
    const Json search = RankingsBody(Board::kStagesCleared, any, 3, {}, "Ali");
    CHECK(search["search"].as_string() == "Ali" && !search.has("page"));
    CHECK(RankingsKey(Board::kMostWins, any, 0) != RankingsKey(Board::kMostWins, any, 1));
    CHECK(RankingsKey(Board::kMostWins, any, 0) != RankingsKey(Board::kStagesCleared, any, 0));
    CHECK(std::size(kBossChoices) == 21 && std::string(kBossChoices[20].wire) == "demon_king");
    CHECK(ClassIndex("fighter") == 0 && ClassIndex("wizard") == 5 && ClassIndex("") == -1);
    // The class filter reads alphabetically; the game's order stays in ClassIndex.
    const char* alphabetical[] = {"All Classes", "Amazon", "Dwarf", "Elf", "Fighter", "Sorceress", "Wizard"};
    for (size_t i = 0; i < std::size(kClasses); ++i) CHECK(std::string(kClasses[i].label) == alphabetical[i]);
    CHECK(ClassIndex("amazon") == 1 && ClassIndex("elf") == 2 && ClassIndex("dwarf") == 3 && ClassIndex("sorceress") == 4);

    // Snapshot boards are All Time only; Characters keeps a class and the character's own difficulty, never a play mode.
    Filters month = any;
    month.period = 1;
    month.difficulty = 3;
    month.mode = 2;
    month.klass = 3;
    const Filters character = Normalize(Board::kCharacterLevel, month);
    CHECK(character.period == 0 && character.difficulty == 3 && character.mode == 0 && character.klass == 3);
    const Filters gold = Normalize(Board::kGoldHeld, month);
    CHECK(gold.period == 0 && gold.difficulty == 0 && gold.klass == 0);
    const Json characters = RankingsBody(Board::kCharacterLevel, month, 1);
    CHECK(characters["board"].as_string() == "character_level" && characters["period"].as_string() == "all");
    CHECK(characters["difficulty"].as_string() == "infernal" && characters["class"].as_string() == "elf" && !characters.has("mode"));
    const Json held = RankingsBody(Board::kGoldHeld, month, 0);
    CHECK(held["board"].as_string() == "gold_held" && !held.has("class") && !held.has("difficulty") && !held.has("np"));
}

void TestColumns() {
    Filters any;
    CHECK(ColumnsFor(Board::kStagesCleared, any).back() == Column::kCount);
    const auto collection = ColumnsFor(Board::kTrophyCollection, any);
    CHECK(collection.size() == 5 && collection[2] == Column::kTrophyGrades && collection.back() == Column::kCompletion);
    CHECK(ColumnsFor(Board::kFastest, any)[4] == Column::kTime);
    CHECK(std::string(ColumnLabel(Column::kCount, Board::kStagesPlayed)) == "Stages Played" &&
          std::string(ColumnLabel(Column::kCount, Board::kStagesCleared)) == "Stages Cleared");
    // Players name each player's Favorite Class; Characters show the in-game name with its class portrait.
    CHECK((ColumnsFor(Board::kStagesPlayed, any) == std::vector<Column>{Column::kRank, Column::kPlayer, Column::kFavorite, Column::kCount}));
    CHECK((ColumnsFor(Board::kGoldHeld, any) == std::vector<Column>{Column::kRank, Column::kPlayer, Column::kFavorite, Column::kGold}));
    CHECK((ColumnsFor(Board::kCharacterLevel, any) ==
           std::vector<Column>{Column::kRank, Column::kCharacter, Column::kPlayer, Column::kDifficulty, Column::kLevel}));
    CHECK(std::string(ColumnLabel(Column::kFavorite, Board::kStagesPlayed)) == "Favorite Class");
}

// The five integrity states of a character: green clean, red never ranks, grey unknown; never the warning yellow. Shared
// resources have their own words; no account or save is classified.
void TestIntegrity() {
    const IntegrityInfo clean = DescribeIntegrity(0);
    CHECK(std::string(clean.label) == "Clean Character" && std::string(clean.detail) == "Eligible for competitive leaderboards" &&
          clean.tone == IntegrityTone::kClean);
    const char* labels[] = {"Cheats Used", "Editor Used", "Cheats & Editor Used"};
    for (int flags = 1; flags <= 3; ++flags) {
        const IntegrityInfo info = DescribeIntegrity(flags);
        CHECK(std::string(info.label) == labels[flags - 1] && info.tone == IntegrityTone::kIneligible &&
              std::string(info.detail) == "Not eligible for new competitive Leaderboard results.");
    }
    for (const std::optional<int> unknown : {std::optional<int>(), std::optional<int>(-1), std::optional<int>(9)}) {
        const IntegrityInfo info = DescribeIntegrity(unknown);
        CHECK(std::string(info.label) == "Unknown Character Integrity" && info.tone == IntegrityTone::kUnknown &&
              std::string(info.detail) == "Character integrity could not be verified");
    }
    const IntegrityInfo gold = DescribeIntegrity(0, IntegrityScope::kShared);
    CHECK(std::string(gold.label) == "Clean Resources" && std::string(gold.detail) == "Gold Held is eligible");
    CHECK(std::string(DescribeIntegrity(2, IntegrityScope::kShared).detail) == "Gold Held is not eligible");
    CHECK(std::string(DescribeIntegrity(-1, IntegrityScope::kShared).label) == "Unknown Resource Integrity");

    // An account with a clean Fighter, an edited Dwarf, a clean Wizard and one unreadable character.
    const std::vector<int> account{0, 2, 0, -1, 7};
    const std::vector<IntegrityCount> counts = CountCharacterIntegrity(account);
    CHECK(counts.size() == 3 && counts[0].count == 2 && std::string(counts[0].info.count) == "Clean Characters");
    CHECK(counts[1].count == 1 && std::string(counts[1].info.count) == "Editor Used");
    CHECK(counts[2].count == 2 && std::string(counts[2].info.count) == "Unknown" && counts[2].info.tone == IntegrityTone::kUnknown);
    CHECK(CountCharacterIntegrity(std::vector<int>{}).empty());
    CHECK(std::string(NoteLabel("editor")) == "Editor Used" && std::string(NoteLabel("cheats")) == "Cheats Used");
    const fs::path source(DCP_SOURCE_DIR);
    const std::string badge = ReadAll(source / "launcher" / "integrity_badge.cpp");
    CHECK(badge.find("Affects ranking eligibility") != std::string::npos && badge.find("Affects integrity") == std::string::npos);
    CHECK(badge.find("DrawIntegrityMark(") != std::string::npos && badge.find("Clean Character") != std::string::npos);
    CHECK(badge.find("IntegrityFieldRow::DrawHint") != std::string::npos &&
          badge.find("if (!hovered && !focused) return;") != std::string::npos);
    const std::string page = ReadAll(source / "launcher" / "leaderboard_page.cpp");
    // My Records and Local Records name no integrity of the account or the save: only characters and Gold Held have one.
    CHECK(page.find("Gameplay Editor Changes") == std::string::npos && page.find("mine.integrity") == std::string::npos &&
          page.find("save_integrity") == std::string::npos);
    CHECK(page.find("DrawIntegrityBadge(ui, c.integrity, false)") != std::string::npos &&
          page.find("DrawIntegrityBadge(ui, mine.gold_integrity, false, leaderboards::IntegrityScope::kShared)") != std::string::npos &&
          page.find("DrawCharacterCounts(ui, integrities)") != std::string::npos && page.find("\"Results not ranked:\"") != std::string::npos);
    CHECK(page.find("mine.gold_rank") == std::string::npos && page.find("ranks at Lv") == std::string::npos);
    const std::string saves = ReadAll(source / "launcher" / "save_page.cpp");
    CHECK(saves.find("DrawCharacterIntegrityRow(ui, \"Character Integrity\"") != std::string::npos &&
          saves.find("\"Online integrity\"") == std::string::npos);
    const std::string online = ReadAll(source / "launcher" / "online_page.cpp");
    CHECK(online.find("DrawCharacterIntegrityRow(ui, \"Character Integrity\"") != std::string::npos &&
          online.find("SessionIntegrityFlags") == std::string::npos);
    CHECK(online.find("Only clean characters qualify for competitive Leaderboards.") != std::string::npos &&
          online.find("Names, colors and appearance changes are safe.") != std::string::npos &&
          online.find("DrawSafeNote(ui, kIntegritySafe, kIntegrityHelp)") != std::string::npos);
    // The words of the old save-wide classification are gone from the launcher, the game and both languages.
    for (const char* file : {"launcher/leaderboard_model.cpp", "launcher/leaderboard_page.cpp", "launcher/online_page.cpp",
                             "launcher/save_page.cpp", "launcher/save_page_model.h", "launcher/editor_page.cpp",
                             "src/runtime_matching2.cpp", "launcher/localization/pt_br_ui_text.cpp"}) {
        const std::string text = ReadAll(source / file);
        for (const char* old : {"Clean Save", "Unknown Integrity\"", "Save integrity could not", "accepts only clean saves",
                                "save's integrity", "Save Integrity\t", "Save integrity\t", "Online integrity"})
            CHECK(text.find(old) == std::string::npos);
    }
}

void TestAnswers() {
    const auto parsed = ParseRankPage(Parse(R"({"total":45,"page":2,"pages":3,"updated":5,"me":{"rank":41,"page":2},"rows":[
        {"rank":41,"name":"Alice","me":true,"friend":false,"class":"elf","count":12},
        {"rank":42,"name":"Bob","me":false,"friend":true,"class":null,"platinum":1,"gold":2,"silver":3,"bronze":4,"total":10,
         "completion":0.2}]})"));
    CHECK(parsed && parsed->total == 45 && parsed->my_rank == 41 && parsed->my_page == 2 && !parsed->search);
    CHECK(parsed && parsed->rows[0].count == 12 && parsed->rows[1].platinum == 1 && parsed->rows[1].completion == 0.2);
    CHECK(!ParseRankPage(Parse(R"({"error":"x"})")));
    CHECK(ParseRankPage(Parse(R"({"total":1,"rows":[],"search":"ali"})"))->search);
    CHECK(MedalOf(1) == Medal::kGold && MedalOf(3) == Medal::kBronze && MedalOf(4) == Medal::kNone);

    // A missing value is unknown, never zero; an older lobby's bosses_defeated is the ranked boss wins.
    const Summary partial = ParseSummary(Parse(R"({"online_players":3,"bosses_defeated":7})"));
    CHECK(partial.online_players == 3 && partial.ranked_boss_wins == 7 && !partial.stages_cleared && !partial.trophies_earned);
    const Summary none = ParseSummary(Json());
    CHECK(!none.online_players && !none.ranked_players && !none.clean_trophy_unlocks);

    const auto stats = ParseTrophyStats(Parse(R"({"participants":4,"platinum_players":1,"hunters":3,"trophy_count":49,
        "average_completion":0.25,"trophies":[{"trophy":7,"grade":"bronze","players":3,"rate":0.75,"ranked_unlocks":1},
        {"trophy":0,"grade":"platinum","players":1,"rate":0.25},{"trophy":9,"grade":"gold","players":0,"rate":null}]})"));
    CHECK(stats && stats->participants == 4 && stats->hunters == 3 && stats->average_completion == 0.25);
    CHECK(stats && stats->trophies[0].grade == 4 && stats->trophies[0].ranked_unlocks == 1 && !stats->trophies[2].rate);
    const auto rarest = Rarest(*stats, 5);
    CHECK(rarest.size() == 2 && rarest[0].trophy == 0 && rarest[1].trophy == 7);
    CHECK(!ParseTrophyStats(Parse("{}")));

    const auto mine = ParseMyRecords(Parse(R"({"name":"Alice","integrity":2,"participating":false,"wins":3,"bosses":[],
        "players":{"stages_played":9,"stages_cleared":5,"best_level":31,"classes":["elf","nope"],"rank":2},
        "trophies":{"total":1,"platinum":0,"gold":0,"silver":0,"bronze":1,"rank":4,
                    "collection":{"count":20,"total":49,"platinum":0,"gold":2,"silver":5,"bronze":13,"rank":1}},
        "notes":{"cheats":2}})"));
    CHECK(mine && !mine->participating && mine->stages_cleared == 5 && mine->best_level == 31 && mine->players_rank == 2);
    CHECK(mine && mine->classes.size() == 1 && mine->has_collection && mine->collection_count == 20 && mine->collection_rank == 1);
    CHECK(mine && mine->trophies_total == 1 && mine->notes.size() == 1);
    CHECK(std::string(NoteLabel("party")) == "Ineligible Party Member" && std::string(IntegrityLabel(std::nullopt)) == "Unknown Character Integrity");
    CHECK(mine && mine->favorite.empty() && !mine->has_gold && mine->characters.empty());

    // Format 4: Favorite Class, characters, Gold Held, and Community's separate class breakdowns.
    const auto rows = ParseRankPage(Parse(R"({"total":2,"rows":[
        {"rank":1,"name":"Bob","character":"Mira","class":"sorceress","level":60,"difficulty":"infernal"},
        {"rank":2,"name":"Ann","favorite":"elf","amount":1234567},{"rank":3,"name":"Cid","favorite":"ninja"}]})"));
    CHECK(rows && rows->rows[0].character == "Mira" && rows->rows[0].difficulty == "infernal" && rows->rows[0].level == 60);
    CHECK(rows && rows->rows[1].favorite == "elf" && rows->rows[1].amount == 1234567 && rows->rows[2].favorite.empty());
    const auto mine4 = ParseMyRecords(Parse(R"({"name":"Ann","integrity":2,"bosses":[],
        "players":{"favorite":"dwarf","classes":["dwarf"]},"gold":{"amount":500,"integrity":0,"rank":3},
        "characters":[{"name":"Lia","class":"elf","level":99,"difficulty":"hard","integrity":2,"ranked_level":30},
                      {"name":"New","class":"fighter","level":3,"integrity":null,"ranked_level":null}]})"));
    CHECK(mine4 && mine4->favorite == "dwarf" && mine4->has_gold && mine4->gold == 500 && mine4->gold_integrity == 0 && mine4->gold_rank == 3);
    CHECK(mine4 && mine4->characters.size() == 2 && mine4->characters[0].ranked_level == 30 && mine4->characters[0].integrity == 2);
    CHECK(mine4 && !mine4->characters[1].integrity && !mine4->characters[1].ranked_level);
    CHECK(ParseSummary(Parse(R"({"ranked_characters":7})")).ranked_characters == 7);
    const auto community = ParseCommunity(Parse(R"({"online":{},"community":{},"classes_of":{
        "characters":[{"class":"elf","n":3},{"class":"wizard","n":1}],"stages":[{"class":"fighter","n":250},{"class":"elf","n":1}],
        "total_characters":4,"ranked_characters":3,"most_played_class":"fighter"}})"));
    CHECK(community && community->has_classes && community->total_characters == 4 && community->most_played_class == "fighter");
    const std::vector<ClassShare> characters = ClassShares(community->class_characters);
    CHECK(characters.size() == 2 && characters[0].klass == "elf" && characters[0].share == "75%" && characters[1].share == "25%");
    const std::vector<ClassShare> stages = ClassShares(community->class_stages);
    CHECK(stages[0].share == "100%" && stages[1].share == "<1%");
    CHECK(!ParseCommunity(Parse(R"({"online":{},"community":{}})"))->has_classes);
}

void TestLocalRecords() {
    const LocalRecords v3 = ParseLocalRecords("DCP Boss Battle 3\nAnn|Elf\tharpy\t5\t3\t1\t1\t45000\n"
                                              "Ann|Elf\t@fight_all\t4\t1\t2\t1\t20\t1500000\n");
    CHECK(v3.found && v3.bosses[0].wins == 3 && v3.clears == 1 && v3.best_clear_ms == 1500000);
    CHECK(!ParseLocalRecords("garbage").found && ParseLocalRecords("").bosses.size() == 20);
}

void TestFormatting() {
    CHECK(FormatTime(-1) == "--" && FormatTime(83456) == "1:23.46" && FormatPercent(0.4166) == "42%");
    const std::string accents = "\xC3\xA1\xC3\xA9\xC3\xAD\xC3\xB3\xC3\xBA\xC3\xA7\xC3\xA3\xC3\xB5\xE2\x98\x85\xF0\x9F\x90\x89";
    CHECK(Ellipsize(accents, 10) == accents && Ellipsize(accents, 6) == "\xC3\xA1\xC3\xA9\xC3\xAD...");
}

// One request in flight; answers only fill their own key; a stuck request times out; retries are bounded.
void TestCache() {
    AnswerCache cache;
    CHECK(cache.Due("players", 0) && !cache.Busy());
    cache.Begin("players", 0);
    CHECK(cache.Busy() && !cache.Due("players", 1));
    // A late Boss Battle answer arriving while Players waits fills only its own key.
    cache.Answer("boss", Parse(R"({"rows":[]})"), 1);
    CHECK(cache.Busy() && !cache.Find("players")->body && cache.Find("boss")->body);
    cache.Answer("players", Parse(R"({"total":0,"rows":[]})"), 2);
    CHECK(!cache.Busy() && !cache.Due("players", 30) && cache.Due("players", 2 + AnswerCache::kTtlSeconds));

    cache.Begin("trophies", 10);
    cache.Expire(10 + AnswerCache::kTimeoutSeconds - 1);
    CHECK(cache.Busy());
    cache.Expire(10 + AnswerCache::kTimeoutSeconds);
    const AnswerCache::Entry* timed = cache.Find("trophies");
    CHECK(!cache.Busy() && timed->error == "timeout" && timed->failure == AnswerCache::Failure::kTransient);
    // One automatic retry, then only the Retry button; a late failure after a timeout changes nothing.
    CHECK(!cache.Due("trophies", 30) && cache.Due("trophies", 25 + AnswerCache::kRetrySeconds));
    cache.Fail("trophies", "link_lost", 40);
    CHECK(cache.Find("trophies")->error == "timeout");
    cache.Begin("trophies", 50);
    cache.Fail("trophies", "unavailable", 51);
    CHECK(!cache.Due("trophies", 1e9));
    cache.Retry("trophies");
    CHECK(cache.Due("trophies", 60));
    // The lobby's own wait for `limit`; a refusal is never retried by itself.
    cache.Begin("summary", 100);
    cache.Fail("summary", "limit", 100, 2500);
    CHECK(!cache.Due("summary", 102) && cache.Due("summary", 102.6));
    cache.Begin("old", 200);
    cache.Fail("old", "bad_request", 200);
    CHECK(cache.Find("old")->failure == AnswerCache::Failure::kRefused && !cache.Due("old", 1e9));
    CHECK(cache.Refresh(300) && cache.Due("old", 300) && !cache.Refresh(301));
    // Another online identity starts from nothing.
    cache.Clear();
    CHECK(!cache.Find("players") && !cache.Busy() && !cache.last_success());
}

void TestTrophyCollection() {
    dcp::TrophyPageContent content;
    CHECK(!dcp::trophy_sync::CollectionOf(content));
    content.np_comm_id = "NPWR03852_00";
    content.unlocks = {{3, 1700000003}, {0, 1700000100}, {48, 0}};
    // Without a Trophy Key the list is unreadable: the IDs still go, with the game's 49 trophies and no grade invented.
    auto keyless = dcp::trophy_sync::CollectionOf(content);
    CHECK(keyless && keyless->total == 49 && keyless->grades.empty() && keyless->unlocks.size() == 3);
    const auto body = dcp::trophy_sync::BodyOf(*keyless);
    CHECK(body && (*body)["np"].as_string() == "NPWR03852_00" && (*body)["format"].as_int() == 1 && (*body)["total"].as_int() == 49);
    CHECK(body && (*body)["mask"].as_string() == dcp::trophy_sync::MaskHex({0, 3, 48}) && (*body)["mask"].as_string().size() == 32);
    CHECK(body && (*body)["times"].items().size() == 2 && !body->has("key") && !body->has("account"));
    CHECK(dcp::trophy_sync::MaskHex({0}) == "00000000000000000000000000000001" &&
          dcp::trophy_sync::MaskHex({127}) == "80000000000000000000000000000000");
    // An id past the set refuses the whole body; the signature changes only with the collection.
    auto bad = *keyless;
    bad.unlocks.push_back({60, 0});
    CHECK(!dcp::trophy_sync::BodyOf(bad));
    auto more = *keyless;
    more.unlocks.push_back({7, 5});
    CHECK(dcp::trophy_sync::Signature(*body) == dcp::trophy_sync::Signature(*dcp::trophy_sync::BodyOf(*keyless)));
    CHECK(dcp::trophy_sync::Signature(*body) != dcp::trophy_sync::Signature(*dcp::trophy_sync::BodyOf(more)));
    // The last accepted signature is kept per account: another identity syncs its own.
    TempDir dir;
    CHECK(dcp::trophy_sync::ReadSent(dir.path(), "42").empty());
    CHECK(dcp::trophy_sync::WriteSent(dir.path(), "42", "abc"));
    CHECK(dcp::trophy_sync::ReadSent(dir.path(), "42") == "abc" && dcp::trophy_sync::ReadSent(dir.path(), "43").empty());
    CHECK(!dcp::trophy_sync::WriteSent(dir.path(), "", "abc"));
}

// A synthetic SAVE0.DAT laid out as save_data.h reads it: every record empty but the ones set.
struct SaveBuilder {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(dcp::kSaveFileSize, 0xCC);
    SaveBuilder() { std::memcpy(bytes.data() + dcp::kSaveMagicOffset, "DCSD", 4); }
    static size_t Record(int slot, int character) {
        return slot * dcp::kDataSlotStride + dcp::kCharacterOffset + character * dcp::kCharacterStride;
    }
    void U32(size_t at, uint32_t v) { std::memcpy(bytes.data() + at, &v, 4); }
    SaveBuilder& Gold(int slot, uint32_t gold) {
        U32(slot * dcp::kDataSlotStride + dcp::kDataSlotGoldOffset, gold);
        return *this;
    }
    // `identity` 0 leaves the game's identity block empty, as a record the game cannot tell apart.
    SaveBuilder& Character(int slot, int character, const char* name, int klass, int level, int difficulty, uint8_t identity) {
        const size_t base = Record(slot, character);
        U32(base, 0);
        bytes[base + dcp::kCharLevel] = uint8_t(level - 1);
        bytes[base + dcp::kCharClass] = uint8_t(klass);
        bytes[base + dcp::kCharColor] = 0;
        bytes[base + dcp::kCharDifficulty] = uint8_t(difficulty);
        std::memset(bytes.data() + base + dcp::kCharName, 0, dcp::kCharNameBytes);
        std::memcpy(bytes.data() + base + dcp::kCharName, name, std::strlen(name));
        for (size_t i = 0; i < dcp::kCharIdentityBytes; ++i) bytes[base + dcp::kCharIdentity + i] = identity ? uint8_t(identity + i) : 0xCC;
        return *this;
    }
    dcp::DiscoveredSave Save(const char* title, const char* dir) {
        U32(dcp::kSaveCrcOffset, dcp::SaveCrc32(bytes));
        dcp::DiscoveredSave save;
        save.title_id = title;
        save.dir_name = dir;
        save.model = dcp::SaveModel::FromBytes(bytes);
        return save;
    }
};

void TestCharacterLineageOnDisk() {
    namespace cs = dcp::character_sync;
    TempDir dir;
    const fs::path file = dir.path() / "savedata" / "1" / "CUSA10454" / "SAVEDATA00" / "SAVE0.DAT";
    const fs::path lineage = dir.path() / "character_lineage.json";
    fs::create_directories(file.parent_path());
    const auto save = SaveBuilder().Character(0, 0, "Zoe", 2, 40, 4, 10).Save("CUSA10454", "SAVEDATA00");
    const auto bytes = save.model.bytes();
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    const auto first = cs::ReadSnapshot(dir.path());
    CHECK(first.complete && first.characters.size() == 1);
    if (!first.complete || first.characters.size() != 1) return;
    const std::string id = first.characters.front().id;
    CHECK(cs::PublishedId(id));
    const auto ledger = Json::parse(ReadAll(lineage)).value_or(Json());
    CHECK(ledger["version"].as_int() == 1 && ledger["current"].members().size() == 1);
    CHECK(ledger["current"]["1/CUSA10454/SAVEDATA00"]["rows"].items().size() == 1);

    const auto saves = dcp::DiscoverSaves(dir.path(), "CUSA10454");
    CHECK(saves.size() == 1);
    if (saves.size() != 1) return;
    dcp::SaveEdit edit(saves.front(), dcp::BackupFolder(dir.path()));
    CHECK(edit.working().SetLevel(0, 0, 41));
    CHECK(edit.Apply() == dcp::SaveEdit::Result::kApplied);
    CHECK(edit.working().SetName(0, 0, "Ana"));
    CHECK(edit.Apply() == dcp::SaveEdit::Result::kApplied);

    const auto reopened = cs::ReadSnapshot(dir.path());
    CHECK(reopened.complete && reopened.characters.size() == 1);
    CHECK(reopened.characters.size() == 1 && reopened.characters.front().id == id &&
          reopened.characters.front().name == "Ana" && reopened.characters.front().level == 41);
    const auto after_edits = Json::parse(ReadAll(lineage)).value_or(Json());
    CHECK(after_edits["archives"].members().size() == 2 && after_edits["pending"].members().empty());

    std::ofstream(lineage, std::ios::binary | std::ios::trunc) << "{}";
    const auto malformed = cs::ReadSnapshot(dir.path());
    CHECK(!malformed.complete && malformed.characters.empty());
    CHECK(ReadAll(lineage) == "{}");
}

void TestCharacterSnapshot() {
    namespace cs = dcp::character_sync;
    TempDir dir;
    const auto flags = [](std::string_view title, std::string_view, std::string_view) { return title == "CUSA10454" ? 0 : 2; };
    auto first = SaveBuilder().Character(0, 0, "Zoe", 2, 40, 4, 10).Gold(0, 5000);
    auto independent = SaveBuilder().Character(0, 0, "Zoe", 2, 40, 4, 10).Gold(0, 900000);
    std::vector<dcp::DiscoveredSave> saves{first.Save("CUSA10454", "SAVEDATA00"), independent.Save("CUSA10209", "SAVEDATA00")};
    const auto snapshot = [&] { return cs::SnapshotOf(saves, flags, cs::CharacterIds(dir.path(), saves)); };
    auto get = [&](std::string_view title, int slot, int character) {
        const auto save = std::ranges::find(saves, title, &dcp::DiscoveredSave::title_id);
        CHECK(save != saves.end());
        if (save == saves.end()) return std::string{};
        const auto view = save->model.Character(slot, character);
        CHECK(view && view->present);
        return view && view->present ? cs::CharacterIds(dir.path(), saves).Published(*save, *view) : std::string{};
    };

    const auto original = get("CUSA10454", 0, 0), other = get("CUSA10209", 0, 0);
    CHECK(cs::PublishedId(original) && cs::PublishedId(other) && original != other);
    const auto first_snapshot = snapshot();
    CHECK(first_snapshot.complete && first_snapshot.characters.size() == 2);
    CHECK(first_snapshot.gold == 5000u && first_snapshot.gold_integrity == 0);
    const auto body = cs::BodyOf(first_snapshot);
    CHECK(body["format"].as_int() == cs::kFormat && body["characters"].items().size() == 2);
    CHECK(body.dump().find("CUSA") == std::string::npos && body.dump().find("SAVEDATA") == std::string::npos);
    std::reverse(saves.begin(), saves.end());
    CHECK(cs::Signature(body) == cs::Signature(cs::BodyOf(snapshot())));

    saves[1] = SaveBuilder().Character(0, 4, "Ana", 2, 45, dcp::kDifficultyUltimate, 10).Gold(0, 5000)
                   .Save("CUSA10454", "SAVEDATA00");
    saves.push_back(SaveBuilder().Character(0, 3, "A", 2, 99, 0, 10).Gold(0, 11).Save("CUSA10487", "SAVEDATA00"));
    CHECK(get("CUSA10454", 0, 4) == original && get("CUSA10209", 0, 0) == other);
    const auto third = get("CUSA10487", 0, 3);
    CHECK(cs::PublishedId(third) && third != original && third != other);
    const auto after_creation = snapshot();
    CHECK(after_creation.complete && after_creation.characters.size() == 3);
    CHECK(!after_creation.characters.empty() && after_creation.characters.front().id == third);
    const auto restored_original = saves[1];
    CHECK(cs::PrepareReplacement(dir.path(), restored_original, restored_original.model.bytes()));
    saves[1] = SaveBuilder().Save("CUSA10454", "SAVEDATA00");
    CHECK(snapshot().characters.size() == 2);
    saves[1] = first.Save("CUSA10454", "SAVEDATA00");
    const auto recreated = get("CUSA10454", 0, 0);
    CHECK(cs::PublishedId(recreated) && recreated != original && recreated != other);
    CHECK(cs::PrepareReplacement(dir.path(), saves[1], restored_original.model.bytes()));
    saves[1] = restored_original;
    CHECK(get("CUSA10454", 0, 4) == original);

    auto copy = restored_original;
    copy.title_id = "CUSA07001";
    saves.push_back(copy);
    CHECK(get("CUSA07001", 0, 4) == original);
    CHECK(snapshot().characters.size() == 3);
    const auto with_copy = snapshot();
    auto merged = std::ranges::find(with_copy.characters, original, &cs::Character::id);
    CHECK(merged != with_copy.characters.end() && merged->integrity == 2 && merged->level == 45);
    CHECK(cs::PrepareReplacement(dir.path(), saves[0], copy.model.bytes()));
    auto imported = copy;
    imported.title_id = saves[0].title_id;
    imported.dir_name = saves[0].dir_name;
    saves[0] = imported;
    CHECK(get("CUSA10209", 0, 4) == original);
    CHECK(snapshot().characters.size() == 2);

    auto same_container = SaveBuilder().Character(0, 0, "George", 3, 101, 4, 90)
        .Character(1, 0, "George", 3, 71, 4, 90).Save("CUSA10454", "OTHER");
    saves.push_back(same_container);
    const cs::CharacterIds doubled(dir.path(), saves);
    const auto george_a = doubled.Published(same_container, *same_container.model.Character(0, 0));
    const auto george_b = doubled.Published(same_container, *same_container.model.Character(1, 0));
    const auto george_raw = dcp::CharacterScope(same_container.model, *same_container.model.Character(0, 0));
    CHECK(cs::PublishedId(george_a) && cs::PublishedId(george_b) && george_a != george_b);
    bool ambiguous = false;
    CHECK(george_raw && doubled.Resolve(same_container.title_id, same_container.dir_name, *george_raw, &ambiguous).empty() && ambiguous);
    CHECK(doubled.Resolve(same_container.title_id, same_container.dir_name, "unknown", &ambiguous).empty() && !ambiguous);
    // The same record in two DATA slots is one character: the game's id names it, and the lobby gets it once.
    CHECK(george_raw && doubled.ResolveCanonical(same_container.title_id, same_container.dir_name, *george_raw, &ambiguous) == george_a &&
          !ambiguous);
    CHECK(doubled.Canonical(same_container, *same_container.model.Character(1, 0)) == george_a);
    CHECK(doubled.Copies(george_a) == (std::vector<std::string>{george_a, george_b}));
    const auto joined = snapshot();
    CHECK(std::ranges::count(joined.characters, std::string("George"), &cs::Character::name) == 1);
    CHECK(joined.copies.contains(george_b) && joined.copies.at(george_b) == george_a);
    dcp::combat::Record first_row{george_a, 3, {}}, duplicate{george_b, 3, {}};
    dcp::combat::At(first_row.totals, dcp::combat::Metric::kTotalDamage) = 100;
    dcp::combat::At(duplicate.totals, dcp::combat::Metric::kTotalDamage) = 40;
    dcp::combat::At(duplicate.totals, dcp::combat::Metric::kHighestHit) = 9;
    const auto one_row = dcp::combat::MergeCopies({duplicate, first_row}, joined.copies);
    CHECK(one_row.size() == 1 && one_row[0].id == george_a && dcp::combat::At(one_row[0].totals, dcp::combat::Metric::kTotalDamage) == 140 &&
          dcp::combat::At(one_row[0].totals, dcp::combat::Metric::kHighestHit) == 9);
    CHECK(dcp::combat::MergeCopies({duplicate, first_row}, {}).size() == 2);

    dcp::combat::Record record{george_b, 3, {}};
    dcp::combat::At(record.totals, dcp::combat::Metric::kDamageTaken) = 15;
    const dcp::combat::Record candidates[]{{}, {george_a, 3, {}}, record, {george_a, 3, {}}};
    const auto records = dcp::combat::DistinctResolvedRecords(candidates);
    CHECK(records.size() == 1 && records.front().id == george_b);
    const std::string batch_id(32, 'a');
    CHECK(dcp::combat::SaveOpenAdventure(dir.path(), batch_id, records, std::span(&record.id, 1)));
    dcp::combat::Recovered recovered;
    CHECK(dcp::combat::RecoverOpenAdventure(dir.path(), &recovered) == dcp::combat::Saved::kSaved);
    CHECK(recovered.eligible.size() == 1 && recovered.eligible.front().id == george_b);
    const auto batch = dcp::combat::BatchOf(recovered.eligible, batch_id);
    const auto& batch_characters = batch["characters"].items();
    CHECK(batch_characters.size() == 1 && batch_characters.front()["id"].as_string() == george_b);
    CHECK(dcp::combat::RecoverOpenAdventure(dir.path(), &recovered) == dcp::combat::Saved::kNothing);

    dcp::DiscoveredSave broken;
    broken.title_id = "CUSA10454";
    broken.dir_name = "SAVE_ERROR";
    broken.error = "bad crc";
    saves.push_back(std::move(broken));
    CHECK(!snapshot().complete);

    CHECK(cs::ReadSent(dir.path(), "42").empty() && cs::WriteSent(dir.path(), "42", "abc") && cs::ReadSent(dir.path(), "42") == "abc");
    const std::string empty = cs::SavesStamp(dir.path());
    const fs::path file = dir.path() / "savedata" / "1" / "CUSA10454" / "SAVEDATA00" / "SAVE0.DAT";
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << "x";
    const std::string one = cs::SavesStamp(dir.path());
    CHECK(empty.empty() && one.find("SAVE0.DAT 1 ") != std::string::npos && one == cs::SavesStamp(dir.path()));
    std::ofstream(dir.path() / "online_integrity.dat", std::ios::binary) << "mark";
    CHECK(cs::SavesStamp(dir.path()) != one);
}

// Rarity needs a difference in popularity: one collection (everything 100%) or equal shares say "Not enough data yet".
void TestRarity() {
    const auto one = ParseTrophyStats(Parse(R"({"participants":1,"trophies":[{"trophy":1,"grade":"bronze","players":1,"rate":1.0},
        {"trophy":2,"grade":"bronze","players":1,"rate":1.0}]})"));
    CHECK(one && Rarest(*one, 5).empty());
    const auto equal = ParseTrophyStats(Parse(R"({"participants":4,"trophies":[{"trophy":1,"players":2,"rate":0.5},
        {"trophy":2,"players":2,"rate":0.5}]})"));
    CHECK(equal && Rarest(*equal, 5).empty());
    const auto mixed = ParseTrophyStats(Parse(R"({"participants":4,"trophies":[{"trophy":1,"players":4,"rate":1.0},
        {"trophy":2,"players":3,"rate":0.75},{"trophy":3,"players":1,"rate":0.25}]})"));
    const auto rare = Rarest(*mixed, 5);
    CHECK(rare.size() == 2 && rare[0].trophy == 3 && rare[1].trophy == 2);
    CHECK(std::string(RankedNoun(Board::kCharacterLevel, 2)) == "ranked characters" &&
          std::string(RankedNoun(Board::kCharacterLevel, 1)) == "ranked character" &&
          std::string(RankedNoun(Board::kStagesCleared, 1)) == "ranked player" &&
          std::string(RankedNoun(Board::kGoldHeld, 3)) == "ranked players");
}

// Show Me scrolls once, only for the answer of exactly what it asked for, to the player's best row.
void TestShowMe() {
    const auto page_with = [](std::vector<bool> me) {
        RankPage page;
        for (size_t i = 0; i < me.size(); ++i) {
            RankRow row;
            row.rank = int(i) + 1;
            row.me = me[i];
            page.rows.push_back(row);
        }
        return std::optional<RankPage>(page);
    };
    ShowMe first;
    first.Request("p0");
    CHECK(first.pending() && first.Take("p0", std::nullopt) == ShowMe::kNone && first.pending());
    CHECK(first.Take("p0", page_with({false, false, true})) == 2 && !first.pending());
    CHECK(first.Take("p0", page_with({true})) == ShowMe::kNone);
    // Another page: the answer on screen for the old page never scrolls; the target's answer does, once.
    ShowMe other;
    other.Request("p3");
    other.Follow("p3");
    CHECK(other.Take("p0", page_with({true})) == ShowMe::kNone && other.pending());
    CHECK(other.Take("p3", page_with({false, true, true})) == 1 && !other.pending());
    // Several characters of one account: the first row is the best placed.
    ShowMe characters;
    characters.Request("c");
    CHECK(characters.Take("c", page_with({false, true, false, true})) == 1);
    // Not on the target page any more: said once.
    ShowMe gone;
    gone.Request("p1");
    CHECK(gone.Take("p1", page_with({false, false})) == ShowMe::kNotRanked && !gone.pending());
    // A filter, page or search changed before the answer: the request ends, and a late answer moves nothing.
    ShowMe moved;
    moved.Request("p2");
    moved.Follow("p2-friends");
    CHECK(!moved.pending() && moved.Take("p2", page_with({true})) == ShowMe::kNone);
    const auto community = ParseCommunity(Parse(R"({"online":{},"community":{},"most_played":[{"boss":"harpy","attempts":40},
        {"boss":"kraken","attempts":12}]})"));
    CHECK(community && community->most_played.size() == 2 && community->most_played[0].count == 40);
    const std::string page = ReadAll(fs::path(DCP_SOURCE_DIR) / "launcher" / "leaderboard_page.cpp");
    // Show Me is a normal button led by the gold star of the player's own rows; an empty board shows no star.
    CHECK(page.find("\"Find Me\"") == std::string::npos && page.find("AccentButton(\"Show Me\"") == std::string::npos);
    const size_t show_me = page.find("bool LeaderboardPage::DrawShowMe(");
    const std::string show_me_body = page.substr(show_me, page.find("\n}\n", show_me) - show_me);
    CHECK(show_me_body.find("ImGui::Button(\"##show_me\"") != std::string::npos &&
          show_me_body.find("Star(draw,") != std::string::npos && show_me_body.find("ui.theme().accent") != std::string::npos &&
          show_me_body.find("GetColorU32(ImGuiCol_Text)") != std::string::npos);
    const size_t empty = page.find("if (shown->rows.empty() && current) {");
    const std::string empty_body = page.substr(empty, page.find("return;", empty) - empty);
    CHECK(empty_body.find("Star(") == std::string::npos && empty_body.find("BoardEmptyHint(board)") != std::string::npos);
    // Each board says how its first record is set, never by a clean save, never repeating the heading.
    for (const Board board : {Board::kMostWins, Board::kFightAllClears, Board::kStagesCleared, Board::kGoldHeld,
                              Board::kCharacterLevel, Board::kTrophyHunters, Board::kTrophyCollection, Board::kTotalDamage}) {
        const std::string hint = BoardEmptyHint(board);
        CHECK(hint.find("clean save") == std::string::npos && hint.find("No ranked players yet") == std::string::npos);
        const auto& rows = dcp::localization::PortugueseBrazilUiText().rows;
        CHECK(std::ranges::any_of(rows, [&](const auto& row) { return row.english == hint && !row.text.empty() && row.text != hint; }));
    }
    CHECK(std::string(BoardEmptyHint(Board::kFastest)).find("Defeat a boss") != std::string::npos);
    CHECK(std::string(BoardEmptyHint(Board::kEnemiesDefeated)).find("Combat statistics") != std::string::npos &&
          std::string(BoardEmptyHint(Board::kDamageTaken)).find("cleared or not") != std::string::npos);
    CHECK(std::string(BoardEmptyHint(Board::kStagesPlayed)).find("Clear a stage") != std::string::npos);
    for (const Board board : {Board::kGoldHeld, Board::kCharacterLevel})
        CHECK(std::string(BoardHelp(board)).find("clean save") == std::string::npos);
    // The Combat badge is centred on the character dropdown's frame.
    const size_t combat_badge = page.find("DrawIntegrityBadge(ui, local->integrity, false);");
    CHECK(combat_badge != std::string::npos &&
          page.rfind("(ImGui::GetFrameHeight() - badge_line) * 0.5f", combat_badge) > page.rfind("ImGui::SameLine();", combat_badge));
    CHECK(page.find("SetScrollHereY(0.5f)") != std::string::npos && page.find("\"MOST CREATED CLASSES\"") != std::string::npos);
}

// The medal layers and the ineligible mark load from the embedded icons; the coin and its numeral are different masks.
void TestRankIcons() {
    for (int i = 0; i < 3; ++i) {
        const std::vector<uint8_t> coin = dcp::RenderFileIcon(dcp::kMedalCoin[i], 32);
        const std::vector<uint8_t> number = dcp::RenderFileIcon(dcp::kMedalNumber[i], 32);
        CHECK(coin.size() == 32 * 32 * 4 && number.size() == coin.size() && coin != number);
        size_t coin_alpha = 0, number_alpha = 0;
        for (size_t k = 3; k < coin.size(); k += 4) {
            coin_alpha += coin[k] > 128;
            number_alpha += number[k] > 128;
        }
        CHECK(number_alpha > 0 && coin_alpha > number_alpha * 3);
    }
    CHECK(!dcp::RenderFileIcon(dcp::kIneligibleIcon, 24).empty() && !dcp::RenderFileIcon(dcp::kMedalRibbon, 24).empty());
    const fs::path source(DCP_SOURCE_DIR);
    for (const char* stray : {"error-svgrepo-com.svg", "1st-place-svgrepo-com.svg", "medal-4-svgrepo-com.svg"}) {
        CHECK(!fs::exists(source / stray));
    }
    const std::string sources = ReadAll(source / "assets" / "launcher" / "icons" / "SOURCES.md");
    for (const char* file : {"`ineligible.svg`", "`medal-1st.svg`", "`medal-2nd.svg`", "`medal-3rd.svg`", "`medal.svg`"}) {
        CHECK(sources.find(file) != std::string::npos);
    }
    CHECK(sources.find("Mariusz Ostrowski") != std::string::npos && sources.find("Mary Akveo") != std::string::npos);
}

// Participation follows Online Play and its own persistent switch; the notice is versioned.
void TestParticipationRules() {
    trg::MemorySettings settings;
    CHECK(!dcp::LeaderboardsConfirmed(settings) && !dcp::LeaderboardsPublishing(settings));
    settings.Set(dcp::kLeaderboardsNoticeKey, "1");
    CHECK(!dcp::LeaderboardsConfirmed(settings));
    settings.Set(dcp::kLeaderboardsNoticeKey, "2");
    CHECK(!dcp::LeaderboardsConfirmed(settings));
    settings.Set(dcp::kLeaderboardsNoticeKey, "3");
    CHECK(dcp::LeaderboardsConfirmed(settings) && dcp::LeaderboardsPublishing(settings));
    settings.Set(dcp::kLeaderboardsNoticeKey, "4");
    CHECK(dcp::LeaderboardsConfirmed(settings) && dcp::LeaderboardsPublishing(settings));
    settings.Set(dcp::kLeaderboardParticipationKey, "0");
    CHECK(dcp::LeaderboardsConfirmed(settings) && !dcp::LeaderboardsPublishing(settings));
    CHECK(dcp::IsOnlineSetting(dcp::kLeaderboardParticipationKey) && dcp::IsOnlineSetting(dcp::kLeaderboardsNoticeKey));
    CHECK(dcp::OnlineConfigOf(settings).leaderboard_participation == false);

    TempDir dir;
    const fs::path file = dir.path() / "dcp.ini";
    const auto saved = [&] {
        dcp::LauncherSettings reopened(file);
        return std::pair{std::atoi(reopened.Get(dcp::kLeaderboardsNoticeKey, "0").c_str()),
                         reopened.GetBool(dcp::kLeaderboardParticipationKey, true)};
    };
    {
        std::ofstream(file) << "online_enabled = 1\nleaderboards_notice = 3\n";
        dcp::LauncherSettings existing(file);
        CHECK(dcp::LeaderboardsConfirmed(existing) && dcp::LeaderboardsPublishing(existing));
    }
    CHECK((saved() == std::pair{dcp::kLeaderboardsNoticeVersion, true}));
    std::ofstream(file) << "online_enabled = 1\nleaderboards_notice = 3\nleaderboard_participation = 0\n";
    {
        dcp::LauncherSettings off(file);
        CHECK(dcp::LeaderboardsConfirmed(off) && !dcp::LeaderboardsPublishing(off));
    }
    CHECK((saved() == std::pair{dcp::kLeaderboardsNoticeVersion, false}));
    std::ofstream(file) << "online_enabled = 1\n";
    {
        dcp::LauncherSettings newcomer(file);
        CHECK(!dcp::LeaderboardsConfirmed(newcomer));
        CHECK(dcp::ConfirmLeaderboards(newcomer));
    }
    CHECK((saved() == std::pair{dcp::kLeaderboardsNoticeVersion, true}));
    const fs::path root(DCP_SOURCE_DIR);
    for (const char* file_name : {"launcher/leaderboard_page.cpp", "launcher/online_settings.cpp", "launcher/online_settings.h",
                                  "launcher/localization/pt_br_ui_text.cpp", "src/boss_battle_telemetry_service.cpp"}) {
        const std::string text = ReadAll(root / file_name);
        for (const char* gone : {"Publish your Combat Statistics", "Publish Combat Statistics", "Until you confirm",
                                 "CombatConfirmed", "kCombatNotice", "combat-notice", "publishing was not confirmed"}) {
            CHECK(text.find(gone) == std::string::npos);
        }
    }
    const std::string banner = ReadAll(root / "launcher" / "leaderboard_page.cpp");
    CHECK(banner.find("if (!LeaderboardsConfirmed(ui.settings()) && DrawLeaderboardsNotice(ui) && hooks_.confirm_notice) "
                      "hooks_.confirm_notice();\n}") != std::string::npos);
    const std::string service = ReadAll(root / "src" / "boss_battle_telemetry_service.cpp");
    CHECK(service.find("bool CombatPublishing(const std::filesystem::path& path) {\n    const LauncherSettings settings(path);\n"
                       "    return LeaderboardsPublishing(settings);\n}") != std::string::npos);
    trg::MemorySettings fresh;
    CHECK(dcp::OnlineConfigOf(fresh).leaderboard_participation);

    const fs::path source(DCP_SOURCE_DIR);
    const std::string page = ReadAll(source / "launcher" / "leaderboard_page.cpp");
    const std::string online = ReadAll(source / "launcher" / "online_page.cpp");
    const std::string client = ReadAll(source / "launcher" / "online_client.cpp");
    CHECK(page.find("DrawLoadingView(ui, text)") != std::string::npos);
    CHECK(page.find("\"Enable Participation\"") != std::string::npos && page.find("\"Go to Online\"") != std::string::npos);
    CHECK(online.find("ui.Toggle(\"Leaderboard Participation\"") != std::string::npos);
    CHECK(client.find("hello.set(\"leaderboard_participation\"") != std::string::npos);
    CHECK(client.find("\"leaderboards.participation\"") != std::string::npos);
    CHECK(page.find("boss.report") == std::string::npos && page.find("cache_->Busy()") != std::string::npos);
    const std::string loader = ReadAll(source / "src" / "loader.c");
    CHECK(loader.find("runtime_online_play_enabled() && dcp_leaderboards_publish(settings_file)") != std::string::npos);
}

void TestCombatRecords() {
    using namespace dcp::combat;
    constexpr auto max = std::numeric_limits<int64_t>::max();
    CHECK(ParseAmount("9223372036854775807") == max && !ParseAmount("9223372036854775808"));
    CHECK(ParseAmount("0") == 0 && !ParseAmount("00") && !ParseAmount("-1") && !ParseAmount("1e3") && !ParseAmount("12 HP"));
    CHECK(!ParseAmount("") && !ParseAmount("01"));

    const auto rank = ParseRankPage(Parse(R"({"board":"total_damage","rows":[{"rank":1,"total_damage":"9007199254740993",
        "damage_taken":"5"},{"rank":2}],"total":2})"));
    CHECK(rank && rank->rows[0].combat == 9007199254740993LL && !rank->rows[1].combat);
    const auto taken = ParseRankPage(Parse(R"({"board":"damage_taken","rows":[{"rank":1,"total_damage":"9","damage_taken":"5"}],
        "total":1})"));
    CHECK(taken && taken->rows[0].combat == 5);
    const auto other = ParseRankPage(Parse(R"({"board":"most_wins","rows":[{"rank":1,"damage_taken":"5"}],"total":1})"));
    CHECK(other && !other->rows[0].combat);

    const auto mine = ParseMyRecords(Parse(R"({"bosses":[],"combat":[
        {"id":"a","name":"A","class":"elf","damage_taken":"9223372036854775807","total_damage":null,"highest_hit":"0"},
        {"id":"b","name":"B","class":"elf","damage_taken":"9223372036854775808"},
        {"id":"c","name":"C","class":"nobody","total_damage":"1"}]})"));
    CHECK(mine && mine->combat.size() == 1 && mine->combat[0].id == "a");
    CHECK(At(mine->combat[0].totals, Metric::kDamageTaken) == max && !At(mine->combat[0].totals, Metric::kTotalDamage));
    CHECK(At(mine->combat[0].totals, Metric::kHighestHit) == 0);
    const auto legacy = ParseMyRecords(Parse(R"({"bosses":[]})"));
    CHECK(legacy && legacy->combat.empty());

    Totals a{}, b{};
    At(a, Metric::kTotalDamage) = 10, At(a, Metric::kHighestHit) = 7;
    At(b, Metric::kTotalDamage) = 5, At(b, Metric::kHighestHit) = 3, At(b, Metric::kCriticalHits) = 1;
    CHECK(Merge(a, b) && At(a, Metric::kTotalDamage) == 15 && At(a, Metric::kHighestHit) == 7 && At(a, Metric::kCriticalHits) == 1);
    CHECK(!At(a, Metric::kEnemiesDefeated));
    Totals full{};
    At(full, Metric::kTotalDamage) = max;
    const Totals before = a;
    CHECK(!Merge(a, full) && a == before);

    TempDir dir;
    const std::string id(32, 'a');
    const std::string other_id(32, 'b');
    CHECK(dcp::combat::ReadLocalRecords(dir.path()).empty());
    {
        std::ofstream first(dir.path() / "combat_statistics.txt");
        first << "DCPCOMBAT 1\n" << id << " 2 30\n";
    }
    const auto upgraded = dcp::combat::ReadLocalRecords(dir.path());
    CHECK(upgraded.size() == 1 && At(upgraded[0].totals, Metric::kDamageTaken) == 30 &&
          !At(upgraded[0].totals, Metric::kTotalDamage));
    Totals adventure{};
    for (const Metric metric : kMetrics) At(adventure, metric) = 0;
    At(adventure, Metric::kTotalDamage) = 900, At(adventure, Metric::kHighestHit) = 120, At(adventure, Metric::kEnemiesDefeated) = 4;
    const std::string stage1(32, '1'), stage2(32, '2'), stage3(32, '3');
    const Record first[] = {{id, 2, adventure}, {other_id, 1, adventure}};
    CHECK(AddLocalRecords(dir.path(), first, stage1) == Saved::kSaved);
    CHECK(AddLocalRecords(dir.path(), first, stage1) == Saved::kAlreadySaved);
    At(adventure, Metric::kHighestHit) = 80;
    const Record second[] = {{id, 2, adventure}};
    CHECK(AddLocalRecords(dir.path(), second, stage2) == Saved::kSaved);
    const Record wrong_class[] = {{id, 3, adventure}};
    CHECK(AddLocalRecords(dir.path(), wrong_class, stage3) == Saved::kFailed);
    CHECK(AddLocalRecords(dir.path(), second, "not an id") == Saved::kFailed);
    Totals empty{};
    for (const Metric metric : kMetrics) At(empty, metric) = 0;
    const Record nothing[] = {{id, 2, empty}};
    CHECK(AddLocalRecords(dir.path(), nothing, stage3) == Saved::kFailed);
    Totals oversized = adventure;
    At(oversized, Metric::kTotalDamage) = kBatchLimit + 1;
    const Record too_big[] = {{id, 2, oversized}};
    CHECK(AddLocalRecords(dir.path(), too_big, stage3) == Saved::kFailed);
    const auto rows = dcp::combat::ReadLocalRecords(dir.path());
    CHECK(rows.size() == 2 && rows[0].id == id);
    CHECK(At(rows[0].totals, Metric::kTotalDamage) == 1800 && At(rows[0].totals, Metric::kHighestHit) == 120);
    CHECK(At(rows[0].totals, Metric::kEnemiesDefeated) == 8 && At(rows[0].totals, Metric::kDamageTaken) == 30);
    CHECK(At(rows[1].totals, Metric::kTotalDamage) == 900);

    Recovered recovered;
    CHECK(RecoverOpenAdventure(dir.path(), &recovered) == Saved::kNothing && recovered.records.empty());
    Totals partial{};
    for (const Metric metric : kMetrics) At(partial, metric) = 0;
    At(partial, Metric::kTotalDamage) = 13521, At(partial, Metric::kHighestHit) = 645, At(partial, Metric::kEnemiesDefeated) = 10;
    const Record in_progress[] = {{other_id, 1, partial}};
    const std::vector<std::string> ranked{other_id};
    CHECK(SaveOpenAdventure(dir.path(), stage3, in_progress, ranked));
    CHECK(fs::exists(dir.path() / "combat_statistics_open.txt"));
    CHECK(RecoverOpenAdventure(dir.path(), &recovered) == Saved::kSaved && recovered.records.size() == 1);
    CHECK(recovered.adventure == stage3 && recovered.eligible.size() == 1 && recovered.eligible[0].id == other_id);
    CHECK(!fs::exists(dir.path() / "combat_statistics_open.txt"));
    CHECK(At(dcp::combat::ReadLocalRecords(dir.path())[1].totals, Metric::kTotalDamage) == 900 + 13521);
    CHECK(SaveOpenAdventure(dir.path(), stage3, in_progress));
    recovered = {};
    CHECK(RecoverOpenAdventure(dir.path(), &recovered) == Saved::kAlreadySaved && recovered.eligible.empty());
    CHECK(At(dcp::combat::ReadLocalRecords(dir.path())[1].totals, Metric::kTotalDamage) == 900 + 13521);
    CHECK(!fs::exists(dir.path() / "combat_statistics_open.txt"));
    CHECK(AddLocalRecords(dir.path(), in_progress, stage3) == Saved::kAlreadySaved);
    {
        std::ofstream(dir.path() / "combat_statistics_open.txt") << "garbage\n";
    }
    CHECK(RecoverOpenAdventure(dir.path(), &recovered) == Saved::kNothing);
    CHECK(!fs::exists(dir.path() / "combat_statistics_open.txt"));

    // A checkpoint written clean, then a cheat: the game dies before the next checkpoint, and the recovery ranks nobody
    // but still keeps the local totals.
    char stage4[33];
    std::snprintf(stage4, sizeof(stage4), "%032x", 0xc4);
    CHECK(SaveOpenAdventure(dir.path(), stage4, in_progress, ranked));
    CHECK(RevokeOpenAdventure(dir.path(), std::string(32, 'e')) && RevokeOpenAdventure(dir.path(), stage4));
    CHECK(RevokeOpenAdventure(dir.path(), stage4));
    recovered = {};
    CHECK(RecoverOpenAdventure(dir.path(), &recovered) == Saved::kSaved && recovered.records.size() == 1 &&
          recovered.eligible.empty());
    CHECK(At(dcp::combat::ReadLocalRecords(dir.path())[1].totals, Metric::kTotalDamage) == 900 + 2 * 13521);
    CHECK(RevokeOpenAdventure(dir.path(), stage4)); // nothing open
    for (int i = 0; i < 70; ++i) {
        char adventure_id[33];
        std::snprintf(adventure_id, sizeof(adventure_id), "%032x", 0x1000 + i);
        const Record each[] = {{other_id, 1, partial}};
        CHECK(AddLocalRecords(dir.path(), each, adventure_id) == Saved::kSaved);
    }
    CHECK(AddLocalRecords(dir.path(), in_progress, std::string(28, '0') + "1045") == Saved::kAlreadySaved);
    CHECK(AddLocalRecords(dir.path(), in_progress, std::string(28, '0') + "1000") == Saved::kSaved);

    const auto batch = BatchOf(rows, std::string(32, 'c'));
    CHECK(batch["kind"].as_string() == "combat" && batch["format"].as_int() == 2 && batch["integrity"].as_int() == 0);
    const dcp::net::Json& character = batch["characters"].items()[0];
    CHECK(character["class"].as_string() == "elf" && character["total_damage"].as_string() == "1800");
    CHECK(character["highest_hit"].as_string() == "120" && character["critical_hits"].as_string() == "0");

    Adventure clean;
    clean.publishing = true;
    clean.cheat_epoch_start = clean.cheat_epoch_end = 4;
    CHECK(Eligible(clean, 0) && IneligibleReason(clean) == nullptr && CharacterIneligibleReason(0) == nullptr);
    const auto reason = [&](auto change) {
        Adventure adventure = clean;
        change(adventure);
        const char* why = IneligibleReason(adventure);
        return std::string(why ? why : "");
    };
    CHECK(reason([](Adventure& a) { a.cheat_epoch_end = 5; }) == "a cheat was used during the adventure");
    CHECK(reason([](Adventure& a) { a.cheats_now = true; }) == "a cheat was used during the adventure");
    CHECK(reason([](Adventure& a) { a.incomplete = true; }).starts_with("a character could not be identified"));
    CHECK(reason([](Adventure& a) { a.remote_incomplete = true; }).starts_with("the host's combat results are unavailable"));
    CHECK(reason([](Adventure& a) { a.publishing = false; }).starts_with("Leaderboards publishing is off"));
    CHECK(std::string(CharacterIneligibleReason(2)) == "character has Editor changes");
    CHECK(std::string(CharacterIneligibleReason(1)) == "character has cheats used");
    CHECK(std::string(CharacterIneligibleReason(-1)) == "character integrity unknown");
    CHECK(!Eligible(clean, 2) && !Eligible(clean, -1) && Eligible(clean, 0));
    CHECK(StageEndOf(4) == StageEnd::kLeft && StageEndOf(3) == StageEnd::kFailed && StageEndOf(0) == StageEnd::kCleared);
    CHECK(StageEndOf(11) == StageEnd::kCleared && StageEndOf(-1) == StageEnd::kLeft);
    CHECK(IntegrityText(2) == "Editor changes" && IntegrityText(3) == "cheats used, Editor changes");
    CHECK(IntegrityText(0) == "clean" && IntegrityText(-1) == "unknown");

    struct Frame {
        int act, round;
        bool seats;
    };
    const auto steps = [](std::initializer_list<Frame> frames) {
        std::vector<SceneStep> out;
        bool open = false;
        for (const Frame& f : frames) {
            const SceneStep step = StepOf(f.act, f.round, open, f.seats);
            if (step == SceneStep::kOpen) open = true;
            else if (step != SceneStep::kNone && step != SceneStep::kContinue) open = false;
            if (step != SceneStep::kNone && step != SceneStep::kContinue) out.push_back(step);
        }
        return out;
    };
    using S = SceneStep;
    const std::vector<S> town_after_stage = steps({{0, 9, true}, {2, 9, true}, {0, 3, true}, {1, 3, true}, {5, 3, true},
                                                   {5, 3, true}, {5, 9, true}, {0, 9, true}});
    CHECK((town_after_stage == std::vector{S::kOpen, S::kFinishStage}));
    const std::vector<S> continued = steps({{0, 3, true}, {5, 3, true}, {0, 4, true}, {5, 4, true}, {0, 9, true}});
    CHECK((continued == std::vector{S::kOpen, S::kFinishStage, S::kOpen, S::kFinishStage}));
    // Tower of Mirages: one round for every floor. The stage-end act runs on each cleared floor and the game raises the
    // floor inside it, so a floor is an adventure of its own; leaving and a game over end it the same way.
    constexpr int kTower = dcp::bosstrace::kRandomDungeonRound;
    static_assert(kTower == 17 && kStageEndAct == 5 && kTownRound == 9);
    const std::vector<S> floors = steps({{0, kTower, true}, {1, kTower, true}, {5, kTower, true}, {5, kTower, true},
                                         {0, kTower, true}, {5, kTower, true}, {0, kTower, true}, {0, 9, true}});
    CHECK((floors == std::vector{S::kOpen, S::kFinishStage, S::kOpen, S::kFinishStage, S::kOpen, S::kFinishTown}));
    const std::vector<S> abandoned = steps({{0, 3, true}, {0, 9, true}});
    CHECK((abandoned == std::vector{S::kOpen, S::kFinishTown}));
    const std::vector<S> title = steps({{0, 3, true}, {-1, -1, false}, {0, 9, true}});
    CHECK((title == std::vector{S::kOpen, S::kFinishTitle}));
    const std::vector<S> idle = steps({{0, 3, false}, {0, -1, true}, {-1, -1, false}});
    CHECK(idle.empty());

    const fs::path source(DCP_SOURCE_DIR);
    for (const char* file : {"src/boss_battle_telemetry_service.cpp", "src/combat_hooks.cpp", "launcher/combat_records.cpp"}) {
        const std::string text = ReadAll(source / file);
        CHECK(text.find("DEBUG_SAULO") == std::string::npos && text.find("getenv") == std::string::npos);
    }
    const std::string service = ReadAll(source / "src" / "boss_battle_telemetry_service.cpp");
    CHECK(service.find("Combat Statistics: adventure ended: %s; competitive: %s") != std::string::npos);
    // A batch is refused for good by the characters the lobby last received, so they are sent before it.
    const size_t send = service.find("Delivery SendCombat(");
    const size_t characters = service.find("SendCharacters(session, g_combat_dir, account, *update)", send);
    CHECK(send != std::string::npos && characters != std::string::npos && characters < service.find("\"leaderboards.combat\"", send));
    CHECK(service.find("character_sync::ResolveRuntimeIdentity(") != std::string::npos);
    // The Editor and the Saves page read a character's integrity where the Online page and the game do.
    for (const char* file : {"launcher/editor_page.cpp", "launcher/save_page.cpp"}) {
        const std::string text = ReadAll(source / file);
        CHECK(text.find("reader.CharactersOf(*save)") != std::string::npos && text.find("ScopeIntegrity(") == std::string::npos);
    }
    for (const char* file : {"launcher/leaderboard_page.cpp", "launcher/launcher.cpp"}) {
        const std::string text = ReadAll(source / file);
        CHECK(text.find("Share (Recommended)") == std::string::npos && text.find("Share Boss Battle Statistics?") == std::string::npos &&
              text.find("Not now") == std::string::npos && text.find("share_statistics_asked") == std::string::npos);
    }
    CHECK(ReadAll(source / "launcher" / "settings.cpp").find("share_statistics_asked") == std::string::npos);
    CHECK(ReadAll(source / "launcher" / "settings.h").find("kShareStatisticsAskedKey") == std::string::npos);
    CHECK(ReadAll(source / "launcher" / "localization" / "pt_br_ui_text.cpp").find("Compartilhar (recomendado)") ==
          std::string::npos);
    CHECK(ReadAll(source / "launcher" / "home_page.cpp").find("Tr(\"Not enough gameplay data yet\")") != std::string::npos);

    Filters filters;
    filters.period = 2;
    filters.klass = 3;
    const auto request = RankingsBody(Board::kTotalDamage, filters, 0, {}, "Elf");
    CHECK(request["board"].as_string() == "total_damage" && request["period"].as_string() == "week" &&
          request["class"].as_string() == "elf" && request["search"].as_string() == "Elf");
}

void TestCombatRemote() {
    uint8_t key[8] = {};
    CHECK(combat_remote_key("0123456789abcdef0123456789abcdef", key));
    CHECK(key[0] == 0x01 && key[1] == 0x23 && key[7] == 0xef);
    CHECK(!combat_remote_key("0123456789abcde", key));
    CHECK(!combat_remote_key("0123456789abcdeg0123456789abcdef", key));
    CHECK(COMBAT_REMOTE_SIZE <= 0x100);

    CombatRemoteSnapshot sent{};
    combat_remote_key("0123456789abcdef0123456789abcdef", sent.adventure);
    sent.round = 5;
    sent.count = 2;
    for (int i = 0; i < 2; ++i) {
        sent.characters[i].seat = uint8_t(i);
        sent.characters[i].klass = uint8_t(i + 1);
        for (int b = 0; b < COMBAT_REMOTE_IDENTITY; ++b) sent.characters[i].identity[b] = uint8_t(0x40 + i + b);
        for (int m = 0; m < COMBAT_REMOTE_METRICS; ++m) sent.characters[i].totals[m] = uint32_t(100 * (i + 1) + m);
    }
    uint8_t payload[COMBAT_REMOTE_SIZE] = {};
    const size_t size = combat_remote_encode(&sent, payload);
    CHECK(size == COMBAT_REMOTE_HEADER + 2 * COMBAT_REMOTE_ENTRY);
    CombatRemoteSnapshot got{};
    CHECK(combat_remote_decode(payload, size, &got) && got.round == 5 && got.count == 2 &&
          std::memcmp(got.adventure, sent.adventure, 8) == 0);
    for (int i = 0; i < 2; ++i) {
        CHECK(combat_remote_same(&got.characters[i], &sent.characters[i]));
        for (int m = 0; m < COMBAT_REMOTE_METRICS; ++m)
            CHECK(got.characters[i].totals[m] == sent.characters[i].totals[m]);
    }
    CHECK(!combat_remote_decode(payload, size - 1, &got));
    CHECK(!combat_remote_decode(payload, size + 1, &got));
    uint8_t other = payload[0];
    payload[0] = 0;
    CHECK(!combat_remote_decode(payload, size, &got));
    payload[0] = other;
    CHECK(!combat_remote_decode(nullptr, size, &got));

    CombatRemoteSnapshot bad = sent;
    bad.characters[0].seat = 4;
    CHECK(combat_remote_encode(&bad, payload) == 0);
    bad = sent;
    bad.characters[0].klass = 6;
    CHECK(combat_remote_encode(&bad, payload) == 0);
    bad = sent;
    bad.characters[0].totals[0] = COMBAT_REMOTE_LIMIT + 1;
    CHECK(combat_remote_encode(&bad, payload) == 0);
    bad = sent;
    bad.count = COMBAT_REMOTE_MAX + 1;
    CHECK(combat_remote_encode(&bad, payload) == 0);

    CHECK(combat_remote_grows(&sent, &sent));
    CHECK(combat_remote_equal(&sent, &sent));
    CombatRemoteSnapshot next = sent;
    next.characters[0].totals[0] += 5;
    CHECK(combat_remote_grows(&sent, &next));
    CHECK(!combat_remote_equal(&sent, &next));
    next.characters[1].totals[3] -= 1;
    CHECK(!combat_remote_grows(&sent, &next));
    next = sent;
    next.characters[0].identity[0] ^= 0xff;
    next.characters[0].totals[0] = 0;
    CHECK(combat_remote_grows(&sent, &next));

    uint32_t totals[COMBAT_REMOTE_METRICS] = {10, 20, 1, 0};
    CombatRemoteCharacter character = sent.characters[0];
    character.totals[0] = 10;
    character.totals[1] = 19;
    character.totals[2] = 2;
    character.totals[3] = 0;
    CHECK(combat_remote_merge(totals, &character));
    CHECK(totals[0] == 10 && totals[1] == 20 && totals[2] == 2 && totals[3] == 0);
    CHECK(!combat_remote_merge(totals, &character));
    character.totals[0] = 11;
    character.totals[1] = 25;
    CHECK(combat_remote_merge(totals, &character));
    CHECK(totals[0] == 11 && totals[1] == 25);

    CombatRemoteCharacter other_character = character;
    other_character.seat = 1;
    other_character.identity[0] ^= 0xff;
    CHECK(!combat_remote_same(&character, &other_character));
}

void TestIconAndLicense() {
    const fs::path source(DCP_SOURCE_DIR);
    const std::string svg = ReadAll(source / "assets" / "launcher" / "icons" / "leaderboards.svg");
    CHECK(svg.find("<svg") != std::string::npos && svg.find('\r') == std::string::npos);
    const std::string sources = ReadAll(source / "assets" / "launcher" / "icons" / "SOURCES.md");
    CHECK(sources.find("| `leaderboards.svg` | Leaderboard Star | Luca Burgio | Iconoir |") != std::string::npos);
    CHECK(ReadAll(source / "packaging" / "licenses" / "THIRD-PARTY-LICENSES.txt").find("Copyright (c) 2021 Luca Burgio") !=
          std::string::npos);
}

} // namespace

int main() {
    TestNavigation();
    TestFilters();
    TestColumns();
    TestAnswers();
    TestLocalRecords();
    TestFormatting();
    TestCache();
    TestTrophyCollection();
    TestCharacterSnapshot();
    TestCharacterLineageOnDisk();
    TestIntegrity();
    TestRarity();
    TestShowMe();
    TestRankIcons();
    TestParticipationRules();
    TestCombatRecords();
    TestCombatRemote();
    TestIconAndLicense();
    if (failures) {
        std::printf("%d Leaderboards check(s) failed\n", failures);
        return 1;
    }
    std::puts("Leaderboards tests passed");
    return 0;
}
