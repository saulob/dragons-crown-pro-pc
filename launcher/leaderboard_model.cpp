#include "leaderboard_model.h"

#include "combat_records.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

namespace dcp::leaderboards {
namespace {

struct BoardInfo {
    Board board;
    const char* wire;
    const char* label;
    const char* help;
    bool timed, uses_boss, needs_boss, boss_filters, uses_class;
};
constexpr BoardInfo kBoards[] = {
    {Board::kMostWins, "most_wins", "Most Bosses Defeated", "Clean Boss Battle wins.", false, true, false, true, true},
    {Board::kFastest, "fastest", "Fastest Boss Kill", "Best time against one boss, at one difficulty and play mode.", true, true,
     true, true, true},
    {Board::kMastery, "mastery", "Boss Mastery", "Different bosses defeated, out of 20.", false, false, false, true, true},
    {Board::kFightAllFastest, "fa_fastest", "All 20 Bosses: Fastest Clear",
     "All 20 bosses in one run (the game's Fight All), fastest combat time.", true, false, false, true, true},
    {Board::kFightAllClears, "fa_clears", "All 20 Bosses: Most Clears", "Runs that defeated all 20 bosses (Fight All).", false,
     false, false, true, true},
    {Board::kFightAllProgress, "fa_progress", "All 20 Bosses: Best Progress", "Most bosses defeated in one run (Fight All).",
     false, false, false, true, true},
    {Board::kStagesCleared, "stages_cleared", "Stages Cleared", "Stages won: the game's own stage clear, not a loss or a stage left.", false, false,
     false, false, true},
    {Board::kStagesPlayed, "stages_played", "Stages Played", "Every stage that reached its end: won, lost or left.", false,
     false, false, false, true},
    {Board::kHighestLevel, "highest_level", "Highest Level", "The character's level at a clean stage end.", false, false, false,
     false, true},
    {Board::kTrophyHunters, "trophy_hunters", "Clean Trophy Unlocks", "New trophies earned with clean play.", false, false,
     false, false, false},
    {Board::kTrophyCollection, "trophy_collection", "Top Trophy Hunters",
     "Each player's shared trophy collection, older trophies included. Not proof of clean play.", false, false, false, false,
     false},
    {Board::kGoldHeld, "gold_held", "Gold Held",
     "The gold each player holds now in their richest save with clean gold: a balance, not the gold earned.", false, false, false, false,
     false},
    {Board::kCharacterLevel, "character_level", "Highest Level", "Each character's level, reached as a clean character.", false,
     false, false, false, true},
    {Board::kTotalDamage, "total_damage", "Total Damage",
     "Damage dealt to enemies, without overkill, in every stage played solo, in local co-op or online.", false, false, false, false, true},
    {Board::kHighestHit, "highest_hit", "Highest Hit", "The largest damage one hit dealt to an enemy.", false, false, false, false,
     true},
    {Board::kEnemiesDefeated, "enemies_defeated", "Enemies Defeated", "Enemies the game counts as defeated by the character.",
     false, false, false, false, true},
    {Board::kCriticalHits, "critical_hits", "Critical Hits", "Hits the game itself marked as critical.", false, false, false,
     false, true},
    {Board::kDamageTaken, "damage_taken", "Damage Taken", "HP lost to hits in every stage played solo, in local co-op or online.",
     false, false, false, false, true},
};

// The game's class order (its class ids), which ClassIndex numbers from 0.
constexpr const char* kGameClasses[] = {"fighter", "amazon", "elf", "dwarf", "sorceress", "wizard"};

const BoardInfo& Info(Board board) {
    for (const BoardInfo& info : kBoards)
        if (info.board == board) return info;
    return kBoards[0];
}

template <size_t N>
int Clamp(int index, const Choice (&)[N]) {
    return index >= 0 && index < int(N) ? index : 0;
}

struct NoteInfo {
    const char* id;
    const char* label;
    bool time_only;
};
constexpr NoteInfo kNotes[] = {
    {"cheats", "Cheats Used", false},
    {"editor", "Editor Used", false},
    {"integrity_unknown", "Unknown Character Integrity", false},
    {"party", "Ineligible Party Member", false},
    {"time_version", "Unsupported Game Version", true},
    {"time_unverified", "Time not ranked: Native High Refresh Rate timing is not verified yet", true},
    {"time_implausible", "Other", true},
    {"other", "Other", false},
};

int64_t Count(const net::Json& value) {
    return std::max<int64_t>(0, value.as_int());
}

std::optional<int64_t> Known(const net::Json& value) {
    if (!value.is_number() || value.as_int(-1) < 0) return std::nullopt;
    return value.as_int();
}

std::vector<NamedCount> Counts(const net::Json& list, const char* key, const char* field) {
    std::vector<NamedCount> out;
    for (const net::Json& item : list.items()) {
        if (!item[key].is_string()) continue;
        out.push_back({item[key].as_string(), Count(item[field])});
    }
    return out;
}

bool ParseNumber(const std::string& text, uint32_t* out) {
    if (text.empty() || text.size() > 10 || text.find_first_not_of("0123456789") != std::string::npos) return false;
    const unsigned long long value = std::strtoull(text.c_str(), nullptr, 10);
    if (value > 0xffffffffull) return false;
    *out = uint32_t(value);
    return true;
}

// "Name|Class" in the file; "Name (Class)" on the page.
std::string CharacterLabel(const std::string& key) {
    const size_t bar = key.rfind('|');
    if (bar == std::string::npos) return key;
    const std::string name = key.substr(0, bar), klass = key.substr(bar + 1);
    if (klass.empty()) return name;
    return name.empty() ? klass : name + " (" + klass + ")";
}

} // namespace

const char* TabLabel(Tab tab) {
    switch (tab) {
    case Tab::kPlayers: return "Players";
    case Tab::kCharacters: return "Characters";
    case Tab::kTrophies: return "Trophies";
    case Tab::kCombat: return "Combat";
    case Tab::kBossBattle: return "Boss Battle";
    case Tab::kCommunity: return "Community";
    case Tab::kMyRecords: return "My Records";
    }
    return "";
}

int TabNeedsVersion(Tab tab) {
    if (tab == Tab::kCombat) return 5;
    if (tab == Tab::kCharacters) return 4;
    return tab == Tab::kPlayers || tab == Tab::kTrophies ? 3 : 1;
}

int BoardNeedsVersion(Board board) {
    switch (board) {
    case Board::kTotalDamage:
    case Board::kHighestHit:
    case Board::kEnemiesDefeated:
    case Board::kCriticalHits:
    case Board::kDamageTaken: return 5;
    case Board::kGoldHeld:
    case Board::kCharacterLevel: return 4;
    case Board::kStagesCleared:
    case Board::kStagesPlayed:
    case Board::kHighestLevel:
    case Board::kTrophyHunters:
    case Board::kTrophyCollection: return 3;
    default: return 1;
    }
}

bool BoardIsSnapshot(Board board) { return board == Board::kGoldHeld || board == Board::kCharacterLevel; }
bool BoardUsesDifficulty(Board board) { return board == Board::kCharacterLevel; }

const char* BoardWire(Board board) { return Info(board).wire; }
bool IsCombatBoard(Board board) {
    return std::find(std::begin(kCombatBoards), std::end(kCombatBoards), board) != std::end(kCombatBoards);
}
const char* BoardLabel(Board board) { return Info(board).label; }
const char* BoardHelp(Board board) { return Info(board).help; }
bool BoardIsTimed(Board board) { return Info(board).timed; }
bool BoardUsesBoss(Board board) { return Info(board).uses_boss; }
bool BoardNeedsBoss(Board board) { return Info(board).needs_boss; }
bool BoardUsesBossFilters(Board board) { return Info(board).boss_filters; }
bool BoardUsesClass(Board board) { return Info(board).uses_class; }

Filters Normalize(Board board, Filters f) {
    f.period = BoardIsSnapshot(board) ? 0 : Clamp(f.period, kPeriods);
    f.klass = BoardUsesClass(board) ? Clamp(f.klass, kClasses) : 0;
    f.difficulty = BoardUsesBossFilters(board) || BoardUsesDifficulty(board) ? Clamp(f.difficulty, kDifficulties) : 0;
    f.mode = BoardUsesBossFilters(board) ? Clamp(f.mode, kModes) : 0;
    f.scope = Clamp(f.scope, kScopes);
    f.boss = Clamp(f.boss, kBossChoices);
    if (BoardIsTimed(board)) {
        if (f.difficulty == 0) f.difficulty = 1;
        if (f.mode == 0) f.mode = 1;
    }
    if (BoardNeedsBoss(board) && f.boss == 0) f.boss = 1;
    if (!BoardUsesBoss(board)) f.boss = 0;
    return f;
}

net::Json RankingsBody(Board board, const Filters& raw, int page, std::string_view np, std::string_view search) {
    const Filters f = Normalize(board, raw);
    net::Json body = net::Json::Object();
    body.set("board", BoardWire(board));
    body.set("period", kPeriods[f.period].wire);
    body.set("scope", kScopes[f.scope].wire);
    if (BoardUsesClass(board)) body.set("class", kClasses[f.klass].wire);
    if (BoardUsesBossFilters(board) || BoardUsesDifficulty(board)) body.set("difficulty", kDifficulties[f.difficulty].wire);
    if (BoardUsesBossFilters(board)) body.set("mode", kModes[f.mode].wire);
    if (BoardUsesBoss(board)) body.set("boss", kBossChoices[f.boss].wire);
    if (board == Board::kTrophyHunters || board == Board::kTrophyCollection) body.set("np", std::string(np));
    if (!search.empty()) body.set("search", std::string(search));
    else body.set("page", std::max(0, page));
    return body;
}

std::string RankingsKey(Board board, const Filters& filters, int page, std::string_view np, std::string_view search) {
    return RankingsBody(board, filters, page, np, search).dump();
}

const char* WireLabel(const Choice* list, size_t count, std::string_view wire) {
    for (size_t i = 0; i < count; ++i)
        if (wire == list[i].wire) return list[i].label;
    return "";
}
const char* ClassLabel(std::string_view wire) { return WireLabel(kClasses, std::size(kClasses), wire); }
const char* DifficultyLabel(std::string_view wire) { return WireLabel(kDifficulties, std::size(kDifficulties), wire); }
const char* ModeLabel(std::string_view wire) { return WireLabel(kModes, std::size(kModes), wire); }
const char* BossLabel(std::string_view wire) { return WireLabel(kBossChoices, std::size(kBossChoices), wire); }

int ClassIndex(std::string_view wire) {
    for (size_t i = 0; i < std::size(kGameClasses); ++i)
        if (wire == kGameClasses[i]) return int(i);
    return -1;
}

std::vector<Column> ColumnsFor(Board board, const Filters& raw) {
    const Filters f = Normalize(board, raw);
    switch (board) {
    case Board::kMostWins: return {Column::kRank, Column::kPlayer, Column::kClass, Column::kWins};
    case Board::kFastest:
    case Board::kFightAllFastest:
        return {Column::kRank, Column::kPlayer, Column::kClass, Column::kLevel, Column::kTime, Column::kDate};
    case Board::kMastery: return {Column::kRank, Column::kPlayer, Column::kProgress};
    case Board::kFightAllClears: return {Column::kRank, Column::kPlayer, Column::kClass, Column::kClears};
    case Board::kFightAllProgress: return {Column::kRank, Column::kPlayer, Column::kClass, Column::kProgress};
    case Board::kStagesCleared:
    case Board::kStagesPlayed: return {Column::kRank, Column::kPlayer, Column::kFavorite, Column::kCount};
    case Board::kHighestLevel: return {Column::kRank, Column::kPlayer, Column::kClass, Column::kFavorite, Column::kLevel};
    case Board::kGoldHeld: return {Column::kRank, Column::kPlayer, Column::kFavorite, Column::kGold};
    case Board::kCharacterLevel:
        return {Column::kRank, Column::kCharacter, Column::kPlayer, Column::kDifficulty, Column::kLevel};
    case Board::kTotalDamage:
    case Board::kHighestHit:
    case Board::kEnemiesDefeated:
    case Board::kCriticalHits:
    case Board::kDamageTaken: return {Column::kRank, Column::kCharacter, Column::kPlayer, Column::kCombat};
    case Board::kTrophyHunters: return {Column::kRank, Column::kPlayer, Column::kTrophyGrades, Column::kCount};
    case Board::kTrophyCollection:
        return {Column::kRank, Column::kPlayer, Column::kTrophyGrades, Column::kCount, Column::kCompletion};
    }
    (void)f;
    return {};
}

const char* RankedNoun(Board board, int64_t count) {
    if (board == Board::kCharacterLevel || IsCombatBoard(board)) return count == 1 ? "ranked character" : "ranked characters";
    return count == 1 ? "ranked player" : "ranked players";
}

const char* ColumnLabel(Column column, Board board) {
    switch (column) {
    case Column::kRank: return "Rank";
    case Column::kPlayer: return "Player";
    case Column::kClass: return "Class";
    case Column::kLevel: return "Level";
    case Column::kWins: return "Wins";
    case Column::kTime: return "Time";
    case Column::kDate: return "Date";
    case Column::kBosses: return "Bosses Defeated";
    case Column::kProgress: return board == Board::kFightAllProgress ? "Bosses Defeated" : "Progress";
    case Column::kClears: return "Clears";
    case Column::kCount:
        return board == Board::kTrophyHunters || board == Board::kTrophyCollection ? "Total"
               : board == Board::kStagesPlayed                                    ? "Stages Played"
                                                                                  : "Stages Cleared";
    case Column::kTrophyGrades: return "";
    case Column::kCompletion: return "Completion";
    case Column::kFavorite: return "Favorite Class";
    case Column::kCharacter: return "Character";
    case Column::kDifficulty: return "Difficulty";
    case Column::kGold: return "Gold";
    case Column::kCombat: return BoardLabel(board);
    }
    return "";
}

std::optional<RankPage> ParseRankPage(const net::Json& body) {
    const char* combat_wire = nullptr;
    for (const Board board : kCombatBoards)
        if (body["board"].as_string() == BoardWire(board)) combat_wire = BoardWire(board);
    if (!body["rows"].is_array() || !body["total"].is_number()) return std::nullopt;
    RankPage page;
    page.total = Count(body["total"]);
    page.page = int(std::max<int64_t>(0, body["page"].as_int()));
    page.pages = int(std::max<int64_t>(1, body["pages"].as_int(1)));
    page.updated = body["updated"].as_int();
    page.search = body["search"].is_string();
    if (body["me"].is_object()) {
        page.my_rank = int(body["me"]["rank"].as_int());
        page.my_page = int(body["me"]["page"].as_int());
    }
    for (const net::Json& item : body["rows"].items()) {
        if (!item.is_object() || !item["rank"].is_number()) continue;
        RankRow row;
        row.rank = int(item["rank"].as_int());
        row.name = Ellipsize(item["name"].as_string(), 32);
        row.me = item["me"].as_bool();
        row.friend_ = item["friend"].as_bool();
        row.klass = item["class"].as_string();
        row.level = int(item["level"].as_int());
        row.wins = Count(item["wins"]);
        row.ms = item["ms"].is_number() ? item["ms"].as_int() : -1;
        row.at = item["at"].as_int();
        row.count = Count(item["count"]);
        row.bosses = int(Count(item["bosses"]));
        row.clears = int(Count(item["clears"]));
        row.progress = int(Count(item["progress"]));
        row.platinum = int(Count(item["platinum"]));
        row.gold = int(Count(item["gold"]));
        row.silver = int(Count(item["silver"]));
        row.bronze = int(Count(item["bronze"]));
        row.total = int(Count(item["total"]));
        if (item["completion"].is_number()) row.completion = std::clamp(item["completion"].as_double(), 0.0, 1.0);
        if (ClassIndex(item["favorite"].as_string()) >= 0) row.favorite = item["favorite"].as_string();
        row.character = Ellipsize(item["character"].as_string(), 16);
        row.difficulty = item["difficulty"].as_string();
        row.amount = Count(item["amount"]);
        if (combat_wire) row.combat = combat::ParseAmount(item[combat_wire].as_string());
        page.rows.push_back(std::move(row));
    }
    return page;
}

void ShowMe::Follow(const std::string& shown_key) {
    if (!target_.empty() && shown_key != target_) target_.clear();
}

int ShowMe::Take(const std::string& key, const std::optional<RankPage>& fresh) {
    if (target_.empty() || key != target_ || !fresh) return kNone;
    target_.clear();
    for (size_t i = 0; i < fresh->rows.size(); ++i)
        if (fresh->rows[i].me) return int(i);
    return kNotRanked;
}

Medal MedalOf(int rank) {
    switch (rank) {
    case 1: return Medal::kGold;
    case 2: return Medal::kSilver;
    case 3: return Medal::kBronze;
    default: return Medal::kNone;
    }
}

Summary ParseSummary(const net::Json& body) {
    Summary s;
    s.online_players = Known(body["online_players"]);
    s.boss_parties = Known(body["boss_battle_parties"]);
    s.ranked_boss_wins = body.has("ranked_boss_wins") ? Known(body["ranked_boss_wins"]) : Known(body["bosses_defeated"]);
    s.ranked_players = Known(body["ranked_players"]);
    s.stages_cleared = Known(body["stages_cleared"]);
    s.trophies_earned = Known(body["trophies_earned"]);
    s.clean_trophy_unlocks = Known(body["clean_trophy_unlocks"]);
    s.ranked_characters = Known(body["ranked_characters"]);
    return s;
}

std::optional<Community> ParseCommunity(const net::Json& body) {
    const net::Json& online = body["online"];
    const net::Json& community = body["community"];
    if (!online.is_object() || !community.is_object()) return std::nullopt;
    Community c;
    c.since = body["since"].as_int();
    c.hardest_min_sample = body["hardest_min_sample"].as_int();
    c.active_parties = Count(online["active_parties"]);
    c.players_in_boss_battle = Count(online["players_in_boss_battle"]);
    c.waiting_for_players = Count(online["waiting_for_players"]);
    c.parties_created = Count(online["parties_created"]);
    c.boss_players = Count(community["players"]);
    c.attempts = Count(community["attempts"]);
    c.individual_wins = Count(community["individual_wins"]);
    c.online_fights_won = Count(community["online_fights_won"]);
    c.fight_all_clears = Count(community["fight_all_clears"]);
    if (community["win_rate"].is_number()) c.win_rate = community["win_rate"].as_double();
    c.most_defeated = Counts(body["most_defeated"], "boss", "wins");
    c.most_played = Counts(body["most_played"], "boss", "attempts");
    c.ranked_classes = Counts(body["ranked_classes"], "class", "players");
    c.difficulties = Counts(body["difficulties"], "difficulty", "attempts");
    for (const net::Json& item : body["hardest"].items()) {
        if (!item["boss"].is_string() || !item["win_rate"].is_number()) continue;
        c.hardest.push_back({item["boss"].as_string(), item["win_rate"].as_double(), Count(item["sample"])});
    }
    const net::Json& combat_totals = body["combat"];
    if (combat_totals.is_object() && Count(combat_totals["characters"]) > 0) {
        c.combat_damage = combat::ParseAmount(combat_totals["total_damage"].as_string());
        c.combat_kills = combat::ParseAmount(combat_totals["enemies_defeated"].as_string());
        c.combat_crits = combat::ParseAmount(combat_totals["critical_hits"].as_string());
    }
    const net::Json& classes = body["classes_of"];
    if (classes.is_object()) {
        c.has_classes = true;
        c.class_characters = Counts(classes["characters"], "class", "n");
        c.class_stages = Counts(classes["stages"], "class", "n");
        c.total_characters = Count(classes["total_characters"]);
        c.ranked_characters = Count(classes["ranked_characters"]);
        if (ClassIndex(classes["most_played_class"].as_string()) >= 0) c.most_played_class = classes["most_played_class"].as_string();
    }
    return c;
}

std::vector<ClassShare> ClassShares(const std::vector<NamedCount>& counts) {
    std::vector<ClassShare> out;
    int64_t total = 0;
    for (const NamedCount& n : counts)
        if (ClassIndex(n.id) >= 0 && n.count > 0) total += n.count;
    for (const NamedCount& n : counts) {
        if (ClassIndex(n.id) < 0 || n.count <= 0) continue;
        const double fraction = double(n.count) / double(total);
        out.push_back({n.id, n.count, fraction < 0.01 ? std::string("<1%") : FormatPercent(fraction)});
    }
    std::stable_sort(out.begin(), out.end(), [](const ClassShare& a, const ClassShare& b) {
        return a.count != b.count ? a.count > b.count : ClassIndex(a.klass) < ClassIndex(b.klass);
    });
    return out;
}

int GradeOf(std::string_view wire) {
    if (wire == "platinum") return 1;
    if (wire == "gold") return 2;
    if (wire == "silver") return 3;
    if (wire == "bronze") return 4;
    return 0;
}

std::optional<TrophyStats> ParseTrophyStats(const net::Json& body) {
    if (!body["trophies"].is_array() || !body["participants"].is_number()) return std::nullopt;
    TrophyStats stats;
    stats.participants = Count(body["participants"]);
    stats.platinum_players = Count(body["platinum_players"]);
    stats.hunters = Count(body["hunters"]);
    stats.trophy_count = Count(body["trophy_count"]);
    if (body["average_completion"].is_number()) stats.average_completion = std::clamp(body["average_completion"].as_double(), 0.0, 1.0);
    stats.since = body["since"].as_int();
    for (const net::Json& item : body["trophies"].items()) {
        if (!item["trophy"].is_number()) continue;
        TrophyStat t;
        t.trophy = int(item["trophy"].as_int());
        t.grade = GradeOf(item["grade"].as_string());
        t.players = Count(item["players"]);
        if (item["rate"].is_number()) t.rate = std::clamp(item["rate"].as_double(), 0.0, 1.0);
        t.ranked_unlocks = Count(item["ranked_unlocks"]);
        stats.trophies.push_back(t);
    }
    return stats;
}

std::vector<TrophyStat> Rarest(const TrophyStats& stats, size_t count) {
    std::vector<TrophyStat> earned;
    bool differ = false;
    int64_t first = -1;
    for (const TrophyStat& t : stats.trophies) {
        if (t.players <= 0) continue;
        if (first < 0) first = t.players;
        differ = differ || t.players != first;
        // A trophy every synced collection holds is never rare.
        if (!t.rate || *t.rate < 1.0) earned.push_back(t);
    }
    if (!differ) return {};
    std::stable_sort(earned.begin(), earned.end(), [](const TrophyStat& a, const TrophyStat& b) {
        return a.players != b.players ? a.players < b.players : a.trophy < b.trophy;
    });
    if (earned.size() > count) earned.resize(count);
    return earned;
}

const char* NoteLabel(std::string_view id) {
    for (const NoteInfo& note : kNotes)
        if (id == note.id) return note.label;
    return "Other";
}

bool NoteIsTimeOnly(std::string_view id) {
    for (const NoteInfo& note : kNotes)
        if (id == note.id) return note.time_only;
    return false;
}

std::optional<MyRecords> ParseMyRecords(const net::Json& body) {
    if (!body["bosses"].is_array()) return std::nullopt;
    MyRecords m;
    m.name = Ellipsize(body["name"].as_string(), 32);
    m.wins = Count(body["wins"]);
    m.mastery = Count(body["mastery"]);
    m.bosses_total = std::max<int64_t>(1, body["bosses_total"].as_int(kBosses));
    if (body["best_boss"].is_object()) {
        m.best_boss = body["best_boss"]["boss"].as_string();
        m.best_boss_ms = body["best_boss"]["ms"].as_int(-1);
    }
    const net::Json& fight_all = body["fight_all"];
    m.fight_all_clears = Count(fight_all["clears"]);
    m.fight_all_best_ms = fight_all["best_ms"].is_number() ? fight_all["best_ms"].as_int() : -1;
    m.fight_all_best_progress = Count(fight_all["best_progress"]);
    m.global_rank = Known(body["global_rank"]);
    m.friends_rank = Known(body["friends_rank"]);
    const net::Json& players = body["players"];
    m.stages_played = Count(players["stages_played"]);
    m.stages_cleared = Count(players["stages_cleared"]);
    m.best_level = Count(players["best_level"]);
    m.players_rank = Known(players["rank"]);
    for (const net::Json& klass : players["classes"].items())
        if (ClassIndex(klass.as_string()) >= 0) m.classes.push_back(klass.as_string());
    m.participating = body["participating"].as_bool(true);
    if (ClassIndex(players["favorite"].as_string()) >= 0) m.favorite = players["favorite"].as_string();
    const auto flags = [](const net::Json& value) -> std::optional<int> {
        if (!value.is_number() || value.as_int(-1) < 0 || value.as_int(-1) > 3) return std::nullopt;
        return int(value.as_int());
    };
    if (body["gold"].is_object()) {
        m.has_gold = true;
        m.gold = Count(body["gold"]["amount"]);
        m.gold_integrity = flags(body["gold"]["integrity"]);
        m.gold_rank = Known(body["gold"]["rank"]);
    }
    for (const net::Json& item : body["characters"].items()) {
        if (!item.is_object() || ClassIndex(item["class"].as_string()) < 0) continue;
        MyCharacter c;
        c.name = Ellipsize(item["name"].as_string(), 16);
        c.klass = item["class"].as_string();
        c.difficulty = item["difficulty"].as_string();
        c.level = int(Count(item["level"]));
        c.integrity = flags(item["integrity"]);
        if (item["ranked_level"].is_number() && item["ranked_level"].as_int() > 0) c.ranked_level = int(item["ranked_level"].as_int());
        m.characters.push_back(std::move(c));
    }
    for (const auto& item : body["combat"].items()) {
        const auto& klass = item["class"].as_string();
        if (ClassIndex(klass) < 0) continue;
        CombatCharacter character{item["id"].as_string(), Ellipsize(item["name"].as_string(), 16), klass, {}, std::nullopt};
        bool any = false;
        for (const combat::Metric metric : combat::kMetrics) {
            any |= (combat::At(character.totals, metric) = combat::ParseAmount(item[combat::MetricWire(metric)].as_string()))
                       .has_value();
        }
        if (any) m.combat.push_back(std::move(character));
    }
    if (body["trophies"].is_object()) {
        const net::Json& t = body["trophies"];
        if (t["collection"].is_object()) {
            const net::Json& c = t["collection"];
            m.has_collection = true;
            m.collection_count = Count(c["count"]);
            m.collection_total = Count(c["total"]);
            m.collection_grades[0] = Count(c["platinum"]);
            m.collection_grades[1] = Count(c["gold"]);
            m.collection_grades[2] = Count(c["silver"]);
            m.collection_grades[3] = Count(c["bronze"]);
            m.collection_rank = Known(c["rank"]);
        }
        m.has_trophies = true;
        m.trophies_total = Count(t["total"]);
        m.trophy_grades[0] = Count(t["platinum"]);
        m.trophy_grades[1] = Count(t["gold"]);
        m.trophy_grades[2] = Count(t["silver"]);
        m.trophy_grades[3] = Count(t["bronze"]);
        m.trophies_rank = Known(t["rank"]);
    }
    m.pending = Count(body["pending"]);
    for (const NoteInfo& note : kNotes) {
        const int64_t n = Count(body["notes"][note.id]);
        if (n > 0) m.notes.push_back({note.id, n});
    }
    for (const net::Json& item : body["bosses"].items()) {
        RankedBoss b;
        b.boss = item["boss"].as_string();
        b.wins = Count(item["wins"]);
        b.ms = item["ms"].is_number() ? item["ms"].as_int() : -1;
        b.at = item["at"].as_int();
        b.klass = item["class"].as_string();
        b.difficulty = item["difficulty"].as_string();
        b.mode = item["mode"].as_string();
        m.bosses.push_back(std::move(b));
    }
    return m;
}

IntegrityInfo DescribeIntegrity(std::optional<int> integrity, IntegrityScope scope) {
    const bool shared = scope == IntegrityScope::kShared;
    const char* not_eligible = shared ? "Gold Held is not eligible" : "Not eligible for new competitive Leaderboard results.";
    if (!integrity || *integrity < 0 || *integrity > 3) {
        return shared ? IntegrityInfo{"Unknown Resource Integrity", "Shared resource integrity could not be verified",
                                      "Unknown", IntegrityTone::kUnknown}
                      : IntegrityInfo{"Unknown Character Integrity", "Character integrity could not be verified", "Unknown",
                                      IntegrityTone::kUnknown};
    }
    switch (*integrity) {
    case 0:
        return shared ? IntegrityInfo{"Clean Resources", "Gold Held is eligible", "Clean", IntegrityTone::kClean}
                      : IntegrityInfo{"Clean Character", "Eligible for competitive leaderboards", "Clean Characters",
                                      IntegrityTone::kClean};
    case 1: return {"Cheats Used", not_eligible, "Cheats Used", IntegrityTone::kIneligible};
    case 2: return {"Editor Used", not_eligible, "Editor Used", IntegrityTone::kIneligible};
    default: return {"Cheats & Editor Used", not_eligible, "Cheats & Editor Used", IntegrityTone::kIneligible};
    }
}

const char* BoardEmptyHint(Board board) {
    if (IsCombatBoard(board)) {
        return "Combat statistics appear when an adventure with a clean character ends, whether the stage was cleared or not.";
    }
    if (std::ranges::find(kBossBoards, board) != std::end(kBossBoards)) {
        return "Defeat a boss in Boss Battle with Online Play on and a clean character to set the first record.";
    }
    switch (board) {
    case Board::kGoldHeld:
    case Board::kCharacterLevel: return "Characters and Gold Held appear here once clean characters are synced with Online Play on.";
    case Board::kTrophyHunters: return "Unlock a trophy with Online Play on and a clean character to set the first record.";
    case Board::kTrophyCollection: return "Trophy collections appear here once they are synced with Online Play on.";
    default: return "Clear a stage with Online Play on and a clean character to set the first record.";
    }
}

const char* IntegrityLabel(std::optional<int> integrity) { return DescribeIntegrity(integrity).label; }

std::vector<IntegrityCount> CountCharacterIntegrity(std::span<const int> integrities) {
    constexpr int kOrder[] = {0, 1, 2, 3, -1};
    std::vector<IntegrityCount> out;
    for (const int kind : kOrder) {
        const auto n = std::ranges::count_if(integrities, [&](int v) { return (v < 0 || v > 3 ? -1 : v) == kind; });
        if (n > 0) out.push_back({DescribeIntegrity(kind), int(n)});
    }
    return out;
}

LocalRecords ParseLocalRecords(std::string_view text) {
    LocalRecords out;
    for (int i = 1; i <= kBosses; ++i) {
        LocalBoss boss;
        boss.boss = kBossChoices[i].wire;
        out.bosses.push_back(std::move(boss));
    }
    std::istringstream in{std::string(text)};
    std::string line;
    if (!std::getline(in, line) || line.rfind("DCP Boss Battle ", 0) != 0) return out;
    const bool v1 = line == "DCP Boss Battle 1";
    out.found = true;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> cells;
        std::istringstream fields(line);
        for (std::string cell; std::getline(fields, cell, '\t');) cells.push_back(cell);
        if (cells.size() < 6) continue;
        if (cells[1] == "@fight_all") {
            uint32_t n[6] = {};
            if (cells.size() != 8) continue;
            bool ok = true;
            for (int i = 0; i < 6; ++i) ok = ok && ParseNumber(cells[size_t(i) + 2], &n[i]);
            if (!ok) continue;
            out.runs += n[0];
            out.clears += n[1];
            out.best_progress = std::max(out.best_progress, std::min<uint32_t>(n[4], kBosses));
            if (n[5] && (!out.best_clear_ms || n[5] < out.best_clear_ms)) out.best_clear_ms = n[5];
            continue;
        }
        const size_t numbers = v1 ? 4 : 5;
        if (cells.size() != numbers + 2) continue;
        uint32_t n[5] = {};
        bool ok = true;
        for (size_t i = 0; i < numbers; ++i) ok = ok && ParseNumber(cells[i + 2], &n[i]);
        if (!ok) continue;
        if (v1) {
            n[4] = n[3];
            n[3] = 0;
        }
        for (LocalBoss& boss : out.bosses) {
            if (boss.boss != cells[1]) continue;
            boss.attempts += n[0];
            boss.wins += n[1];
            boss.deaths += n[2];
            boss.quits += n[3];
            if (n[4] && (!boss.best_ms || n[4] < boss.best_ms)) {
                boss.best_ms = n[4];
                boss.best_character = CharacterLabel(cells[0]);
            }
        }
    }
    for (const LocalBoss& boss : out.bosses) {
        out.wins += boss.wins;
        out.mastery += boss.wins > 0;
    }
    return out;
}

LocalRecords ReadLocalRecords(const std::filesystem::path& user_dir) {
    std::ifstream in(user_dir / "boss_battle.dat", std::ios::binary);
    if (!in) return ParseLocalRecords("");
    std::ostringstream text;
    text << in.rdbuf();
    return ParseLocalRecords(text.str());
}

std::string FormatTime(int64_t ms) {
    if (ms < 0) return "--";
    const int64_t centis = (ms + 5) / 10;
    const int64_t hours = centis / 360000, minutes = centis / 6000 % 60, seconds = centis / 100 % 60, rest = centis % 100;
    char text[40];
    if (hours > 0) {
        std::snprintf(text, sizeof(text), "%lld:%02lld:%02lld.%02lld", (long long)hours, (long long)minutes,
                      (long long)seconds, (long long)rest);
    } else {
        std::snprintf(text, sizeof(text), "%lld:%02lld.%02lld", (long long)minutes, (long long)seconds, (long long)rest);
    }
    return text;
}

std::string FormatDate(int64_t unix_ms) {
    if (unix_ms <= 0) return "--";
    const std::time_t seconds = std::time_t(unix_ms / 1000);
    std::tm utc{};
#ifdef _WIN32
    if (gmtime_s(&utc, &seconds) != 0) return "--";
#else
    if (!gmtime_r(&seconds, &utc)) return "--";
#endif
    char text[16];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
    return text;
}

std::string FormatPercent(double fraction) {
    if (!std::isfinite(fraction) || fraction < 0) return "--";
    return std::to_string(int(std::lround(std::min(fraction, 1.0) * 100.0))) + "%";
}

std::string Ellipsize(std::string_view text, size_t max_chars) {
    std::vector<size_t> starts;
    for (size_t i = 0; i < text.size();) {
        starts.push_back(i);
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        const size_t length = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : lead >= 0xc0 ? 2 : 1;
        i += std::min(length, text.size() - i);
    }
    if (starts.size() <= max_chars) return std::string(text);
    const size_t keep = max_chars > 3 ? max_chars - 3 : 0;
    return std::string(text.substr(0, starts[keep])) + "...";
}

AnswerCache::Failure AnswerCache::Classify(const std::string& code) {
    if (code == "limit") return Failure::kLimited;
    if (code == "bad_request" || code == "no_session") return Failure::kRefused;
    if (code == "unsupported") return Failure::kUnsupported;
    return Failure::kTransient;
}

bool AnswerCache::Due(const std::string& key, double now) const {
    const auto it = entries_.find(key);
    if (it == entries_.end()) return true;
    const Entry& e = it->second;
    if (e.loading) return false;
    if (!e.error.empty()) return now >= e.retry_at;
    return !e.body || now - e.fetched_at >= kTtlSeconds || e.fetched_at < refreshed_at_;
}

void AnswerCache::Begin(const std::string& key, double now) {
    const auto [it, created] = entries_.try_emplace(key);
    it->second.loading = true;
    it->second.started_at = now;
    in_flight_ = &it->first;
    Trim();
}

void AnswerCache::Answer(const std::string& key, const net::Json& body, double now) {
    Entry& e = entries_[key];
    e.body = body;
    e.error.clear();
    e.failure = Failure::kNone;
    e.retries = 0;
    e.fetched_at = now;
    e.loading = false;
    if (in_flight_ && *in_flight_ == key) in_flight_ = nullptr;
    last_success_ = now;
    Trim();
}

void AnswerCache::Fail(const std::string& key, const std::string& code, double now, int64_t retry_ms) {
    Entry& e = entries_[key];
    if (!e.loading && !e.error.empty()) return;
    e.error = code.empty() ? "unavailable" : code;
    e.failure = Classify(e.error);
    e.loading = false;
    if (in_flight_ && *in_flight_ == key) in_flight_ = nullptr;
    switch (e.failure) {
    case Failure::kLimited: e.retry_at = now + std::max(1.0, double(retry_ms) / 1000.0); break;
    case Failure::kTransient: e.retry_at = e.retries++ == 0 ? now + kRetrySeconds : 1e18; break;
    default: e.retry_at = 1e18; break;
    }
}

void AnswerCache::Expire(double now) {
    if (!in_flight_) return;
    const std::string key = *in_flight_;
    const Entry& e = entries_.at(key);
    if (e.loading && now - e.started_at >= kTimeoutSeconds) Fail(key, "timeout", now);
}

void AnswerCache::Retry(const std::string& key) {
    if (const auto it = entries_.find(key); it != entries_.end() && !it->second.loading) {
        it->second.error.clear();
        it->second.failure = Failure::kNone;
        it->second.retries = 0;
        it->second.retry_at = -1e9;
    }
}

bool AnswerCache::Refresh(double now) {
    if (now - refreshed_at_ < kManualGapSeconds) return false;
    refreshed_at_ = now;
    for (auto& [key, e] : entries_) {
        if (e.failure == Failure::kLimited) continue;
        e.error.clear();
        e.failure = Failure::kNone;
        e.retries = 0;
        e.retry_at = -1e9;
    }
    return true;
}

const AnswerCache::Entry* AnswerCache::Find(const std::string& key) const {
    const auto it = entries_.find(key);
    return it == entries_.end() ? nullptr : &it->second;
}

void AnswerCache::Clear() {
    entries_.clear();
    in_flight_ = nullptr;
    last_success_.reset();
    refreshed_at_ = -1e9;
}

void AnswerCache::Trim() {
    while (entries_.size() > kMaxKeys) {
        auto oldest = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.loading) continue;
            if (oldest == entries_.end() || it->second.fetched_at < oldest->second.fetched_at) oldest = it;
        }
        if (oldest == entries_.end()) return;
        entries_.erase(oldest);
    }
}

} // namespace dcp::leaderboards
