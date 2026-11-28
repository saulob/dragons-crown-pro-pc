// The Leaderboards page's data without a window or a network: boards and filters, request bodies, answers, the request
// cache, the trophy collection body, and the rules that keep participation tied to Online Play.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <string>

#include <cmath>

#include "character_sync.h"
#include "leaderboard_model.h"
#include "page_icons.h"
#include "online_client.h"
#include "online_settings.h"
#include "save_data.h"
#include "save_discovery.h"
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
    CHECK(std::string(TabLabel(kTabs[3])) == "Boss Battle" && std::string(TabLabel(kTabs[4])) == "Community");
    CHECK(std::size(kTabs) == 6 && std::string(TabLabel(kTabs[5])) == "My Records");
    CHECK(TabNeedsVersion(Tab::kPlayers) == 3 && TabNeedsVersion(Tab::kTrophies) == 3 && TabNeedsVersion(Tab::kBossBattle) == 1);
    CHECK(TabNeedsVersion(Tab::kCharacters) == 4 && TabNeedsVersion(Tab::kCommunity) == 1 && TabNeedsVersion(Tab::kMyRecords) == 1);
    // Gold Held sits with the Players boards but needs format 4; the older Players boards still work on a format 3 lobby.
    CHECK(kPlayerBoards[3] == Board::kGoldHeld && BoardNeedsVersion(Board::kGoldHeld) == 4 &&
          BoardNeedsVersion(Board::kStagesCleared) == 3 && BoardNeedsVersion(Board::kMostWins) == 1);
    CHECK(kCharacterBoards[0] == Board::kCharacterLevel && BoardNeedsVersion(Board::kCharacterLevel) == 4);
    CHECK(std::string(BoardLabel(Board::kGoldHeld)) == "Gold Held" && std::string(BoardHelp(Board::kGoldHeld)).find("not the gold earned") !=
                                                                          std::string::npos);
    CHECK(dcp::OnlineClient::kLeaderboardsFormat == 4);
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

// The five integrity states: green clean, red never ranks, grey unknown; never the warning yellow.
void TestIntegrity() {
    const IntegrityInfo clean = DescribeIntegrity(0);
    CHECK(std::string(clean.label) == "Clean Save" && std::string(clean.detail) == "Eligible for competitive leaderboards" &&
          clean.tone == IntegrityTone::kClean);
    const char* labels[] = {"Cheats Used", "Editor Used", "Cheats & Editor Used"};
    for (int flags = 1; flags <= 3; ++flags) {
        const IntegrityInfo info = DescribeIntegrity(flags);
        CHECK(std::string(info.label) == labels[flags - 1] && info.tone == IntegrityTone::kIneligible &&
              std::string(info.detail) == "Not eligible for competitive leaderboards");
    }
    for (const std::optional<int> unknown : {std::optional<int>(), std::optional<int>(-1), std::optional<int>(9)}) {
        const IntegrityInfo info = DescribeIntegrity(unknown);
        CHECK(std::string(info.label) == "Unknown Integrity" && info.tone == IntegrityTone::kUnknown &&
              std::string(info.detail) == "Save integrity could not be verified");
    }
    CHECK(std::string(NoteLabel("editor")) == "Editor Used" && std::string(NoteLabel("cheats")) == "Cheats Used");
    const fs::path source(DCP_SOURCE_DIR);
    const std::string badge = ReadAll(source / "launcher" / "integrity_badge.cpp");
    CHECK(badge.find("warn_dot") == std::string::npos && badge.find("good_dot") != std::string::npos);
    const std::string page = ReadAll(source / "launcher" / "leaderboard_page.cpp");
    CHECK(page.find("Gameplay Editor Changes") == std::string::npos && page.find("DrawIntegrityBadge(ui, mine.integrity, true)") !=
                                                                          std::string::npos);
    CHECK(ReadAll(source / "launcher" / "save_page.cpp").find("DrawIntegrityRow(ui, \"Online integrity\"") != std::string::npos);
    CHECK(ReadAll(source / "launcher" / "online_page.cpp").find("DrawIntegrityRow(ui, \"Save integrity\"") != std::string::npos);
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

    const auto mine = ParseMyRecords(Parse(R"({"name":"Alice","integrity":0,"participating":false,"wins":3,"bosses":[],
        "players":{"stages_played":9,"stages_cleared":5,"best_level":31,"classes":["elf","nope"],"rank":2},
        "trophies":{"total":1,"platinum":0,"gold":0,"silver":0,"bronze":1,"rank":4,
                    "collection":{"count":20,"total":49,"platinum":0,"gold":2,"silver":5,"bronze":13,"rank":1}},
        "notes":{"cheats":2}})"));
    CHECK(mine && !mine->participating && mine->stages_cleared == 5 && mine->best_level == 31 && mine->players_rank == 2);
    CHECK(mine && mine->classes.size() == 1 && mine->has_collection && mine->collection_count == 20 && mine->collection_rank == 1);
    CHECK(mine && mine->trophies_total == 1 && mine->notes.size() == 1);
    CHECK(std::string(NoteLabel("party")) == "Ineligible Party Member" && std::string(IntegrityLabel(std::nullopt)) == "Unknown Integrity");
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

// Characters once each by the game's own identity, the best clean copy first; Gold Held a balance of clean saves only.
void TestCharacterSnapshot() {
    namespace cs = dcp::character_sync;
    std::vector<dcp::DiscoveredSave> saves;
    saves.push_back(SaveBuilder()
                        .Character(0, 0, "Lia", 2, 40, 4, 10)
                        .Character(0, 1, "Grum", 3, 10, 99, 40)
                        .Character(0, 2, "Ghost", 0, 70, 0, 0)
                        .Gold(0, 5000)
                        .Gold(1, 99999)
                        .Save("CUSA10454", "CLEAN"));
    // A backup copy that was edited later: the same Lia at a higher level, and a character only it has.
    saves.push_back(SaveBuilder()
                        .Character(1, 0, "Lia", 2, 60, 4, 10)
                        .Character(1, 5, "Wiz", 5, 5, 7, 70)
                        .Gold(1, 900000)
                        .Save("CUSA07001", "EDITED"));
    const auto integrity = [](std::string_view, std::string_view dir) -> std::optional<uint32_t> {
        return dir == "CLEAN" ? std::optional<uint32_t>(0) : std::optional<uint32_t>(2);
    };
    const cs::Snapshot snapshot = cs::SnapshotOf(saves, integrity);
    CHECK(snapshot.complete && snapshot.characters.size() == 3);
    CHECK(snapshot.characters[0].name == "Lia" && snapshot.characters[0].level == 40 && snapshot.characters[0].integrity == 0);
    CHECK(snapshot.characters[1].name == "Grum" && snapshot.characters[2].name == "Wiz" && snapshot.characters[2].integrity == 2);
    CHECK(snapshot.gold == 5000u && snapshot.gold_integrity == 0);
    // The same identity in another class is another character; one id per identity and class.
    CHECK(snapshot.characters[0].id.size() == 32 && snapshot.characters[0].id != snapshot.characters[1].id);

    const Json body = cs::BodyOf(snapshot);
    CHECK(body["format"].as_int() == 1 && body["characters"].items().size() == 3 && body["gold"]["amount"].as_int() == 5000);
    const Json& lia = body["characters"].items()[0];
    CHECK(lia["class"].as_string() == "elf" && lia["difficulty"].as_string() == "infernal" && lia["integrity"].as_int() == 0);
    CHECK(body["characters"].items()[1]["difficulty"].as_string() == "ultimate" && !body["characters"].items()[2].has("difficulty"));
    const std::string text = body.dump();
    CHECK(text.find("CUSA") == std::string::npos && text.find("EDITED") == std::string::npos && !body.has("inventory"));
    CHECK(cs::Signature(body) == cs::Signature(cs::BodyOf(cs::SnapshotOf(saves, integrity))));

    // Without a clean save the largest balance still goes, with its flags, so a ranked gold leaves the board.
    const cs::Snapshot edited = cs::SnapshotOf(std::span(saves).subspan(1), integrity);
    CHECK(edited.gold == 900000u && edited.gold_integrity == 2);
    const cs::Snapshot unknown = cs::SnapshotOf(saves, [](std::string_view, std::string_view) { return std::optional<uint32_t>(); });
    CHECK(unknown.gold == 900000u && unknown.gold_integrity == -1 && !cs::BodyOf(unknown)["gold"].has("integrity"));
    CHECK(!cs::BodyOf(unknown)["characters"].items()[0].has("integrity"));

    // A save that cannot be read (the game may be writing it) makes the snapshot incomplete: never sent.
    dcp::DiscoveredSave broken;
    broken.title_id = "CUSA10454";
    broken.error = "bad crc";
    saves.push_back(std::move(broken));
    CHECK(!cs::SnapshotOf(saves, integrity).complete);

    TempDir dir;
    CHECK(cs::ReadSent(dir.path(), "42").empty() && cs::WriteSent(dir.path(), "42", "abc") && cs::ReadSent(dir.path(), "42") == "abc");
    const std::string empty = cs::SavesStamp(dir.path());
    const fs::path file = dir.path() / "savedata" / "1" / "CUSA10454" / "SAVEDATA00" / "SAVE0.DAT";
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << "x";
    const std::string one = cs::SavesStamp(dir.path());
    CHECK(empty.empty() && one.find("SAVE0.DAT 1 ") != std::string::npos && one == cs::SavesStamp(dir.path()));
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
    CHECK(page.find("\"Find Me\"") == std::string::npos && page.find("ui.AccentButton(\"Show Me\"") != std::string::npos);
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
    settings.Set(dcp::kLeaderboardParticipationKey, "0");
    CHECK(dcp::LeaderboardsConfirmed(settings) && !dcp::LeaderboardsPublishing(settings));
    CHECK(dcp::IsOnlineSetting(dcp::kLeaderboardParticipationKey) && dcp::IsOnlineSetting(dcp::kLeaderboardsNoticeKey));
    CHECK(dcp::OnlineConfigOf(settings).leaderboard_participation == false);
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
    TestIntegrity();
    TestRarity();
    TestShowMe();
    TestRankIcons();
    TestParticipationRules();
    TestIconAndLicense();
    if (failures) {
        std::printf("%d Leaderboards check(s) failed\n", failures);
        return 1;
    }
    std::puts("Leaderboards tests passed");
    return 0;
}
