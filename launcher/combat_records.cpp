#include "combat_records.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <sstream>

#include "character_integrity.h"
#include "character_sync.h"
#include "save_discovery.h"

namespace dcp::combat {

std::vector<Record> DistinctResolvedRecords(std::span<const Record> candidates) {
    std::vector<Record> records;
    for (const auto& candidate : candidates) {
        if (!candidate.id.empty() && std::ranges::count(candidates, candidate.id, &Record::id) == 1)
            records.push_back(candidate);
    }
    return records;
}

TotalsOwner OwnerOfTotals(const std::string& published, const character_sync::RuntimeIdentity& identity) {
    if (identity.id.empty()) return TotalsOwner::kWaiting;
    return published.empty() || published == identity.id ? TotalsOwner::kNamed : TotalsOwner::kConflicting;
}
namespace {

constexpr char kFile[] = "combat_statistics.txt";
constexpr char kHeader[] = "DCPCOMBAT 2";
constexpr char kFirstHeader[] = "DCPCOMBAT 1";
constexpr char kUnavailable[] = "-";

bool IsId(std::string_view id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

template <size_t N>
std::string_view IdOf(const char (&id)[N]) {
    return {id, size_t(std::find(id, id + N, '\0') - id)};
}

bool Combine(std::optional<int64_t>& into, const std::optional<int64_t>& add, Metric metric) {
    if (!add) return true;
    if (!into || IsMaximum(metric)) {
        into = into ? std::max(*into, *add) : *add;
        return true;
    }
    if (*into > std::numeric_limits<int64_t>::max() - *add) return false;
    *into += *add;
    return true;
}

bool HasData(const Totals& totals) {
    for (const auto& value : totals)
        if (value && *value > 0) return true;
    return false;
}

} // namespace

const char* MetricWire(Metric metric) {
    switch (metric) {
    case Metric::kTotalDamage: return "total_damage";
    case Metric::kHighestHit: return "highest_hit";
    case Metric::kEnemiesDefeated: return "enemies_defeated";
    case Metric::kCriticalHits: return "critical_hits";
    case Metric::kDamageTaken: return "damage_taken";
    }
    return "";
}

const char* MetricLabel(Metric metric) {
    switch (metric) {
    case Metric::kTotalDamage: return "Total Damage";
    case Metric::kHighestHit: return "Highest Hit";
    case Metric::kEnemiesDefeated: return "Enemies Defeated";
    case Metric::kCriticalHits: return "Critical Hits";
    case Metric::kDamageTaken: return "Damage Taken";
    }
    return "";
}

SceneStep StepOf(int act, int round, bool open, bool seats) {
    if (act < 0) return open ? SceneStep::kFinishTitle : SceneStep::kNone;
    if (act == kStageEndAct) return open ? SceneStep::kFinishStage : SceneStep::kNone;
    if (round == kTownRound) return open ? SceneStep::kFinishTown : SceneStep::kNone;
    if (round < 0 || !seats) return SceneStep::kNone;
    return open ? SceneStep::kContinue : SceneStep::kOpen;
}

const char* StageEndText(StageEnd end) {
    switch (end) {
    case StageEnd::kNone: return "no stage result";
    case StageEnd::kCleared: return "stage cleared";
    case StageEnd::kFailed: return "game over";
    case StageEnd::kLeft: return "stage left";
    }
    return "";
}

StageEnd StageEndOf(int end_kind) {
    constexpr int kGameOver = 3;
    if (end_kind >= 0 && end_kind <= 11 && (0xf07 >> end_kind & 1)) return StageEnd::kCleared;
    return end_kind == kGameOver ? StageEnd::kFailed : StageEnd::kLeft;
}

const char* IneligibleReason(const Adventure& a) {
    if (a.incomplete) return "a character could not be identified or a total overflowed";
    if (a.remote_incomplete) return "the host's combat results are unavailable";
    if (a.cheats_now || a.cheat_epoch_start != a.cheat_epoch_end) return "a cheat was used during the adventure";
    if (!a.publishing) return "Leaderboards publishing is off (Online Play, Leaderboard Participation or the Leaderboards notice)";
    return nullptr;
}

const char* CharacterIneligibleReason(int integrity) {
    if (integrity < 0) return "character integrity unknown";
    if (integrity & 2) return "character has Editor changes";
    if (integrity != 0) return "character has cheats used";
    return nullptr;
}

std::string IntegrityText(int integrity) {
    if (integrity < 0) return "unknown";
    if (integrity == 0) return "clean";
    std::string text;
    if (integrity & 1) text = "cheats used";
    if (integrity & 2) text += text.empty() ? "Editor changes" : ", Editor changes";
    return text;
}

bool Merge(Totals& into, const Totals& add) {
    Totals merged = into;
    for (const Metric metric : kMetrics)
        if (!Combine(At(merged, metric), At(add, metric), metric)) return false;
    into = merged;
    return true;
}

std::optional<int64_t> ParseAmount(std::string_view text) {
    if (text.empty() || text.front() < '0' || text.front() > '9' || (text.size() > 1 && text.front() == '0'))
        return std::nullopt;
    int64_t amount = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), amount);
    if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return amount;
}

namespace {

constexpr char kOpenFile[] = "combat_statistics_open.txt";
constexpr char kOpenHeader[] = "DCPCOMBAT OPEN 1";
constexpr char kAdventure[] = "adventure";
constexpr size_t kKeptAdventures = 64;

constexpr char kPublish[] = "publish";

struct Parsed {
    std::vector<Record> records;
    std::vector<std::string> adventures, publish;
};

bool ReadRecordLine(const std::string& line, bool first, Record& record) {
    std::istringstream fields(line);
    if (!(fields >> record.id >> record.klass) || !(IsId(record.id) || character_sync::PublishedId(record.id)) || !character_sync::ClassWire(record.klass)) return false;
    bool valid = true;
    if (first) {
        std::string value;
        const auto amount = fields >> value ? ParseAmount(value) : std::nullopt;
        valid = amount.has_value();
        At(record.totals, Metric::kDamageTaken) = amount;
    } else {
        for (const Metric metric : kMetrics) {
            std::string value;
            if (!(fields >> value)) valid = false;
            else if (value != kUnavailable) valid = valid && (At(record.totals, metric) = ParseAmount(value)).has_value();
        }
    }
    return valid && HasData(record.totals);
}

std::optional<Parsed> ReadFile(const std::filesystem::path& file, std::initializer_list<std::string_view> headers) {
    std::ifstream in(file);
    std::string header;
    if (!std::getline(in, header) || std::find(headers.begin(), headers.end(), header) == headers.end()) return std::nullopt;
    Parsed parsed;
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with(std::string(kAdventure) + ' ')) {
            const std::string id = line.substr(sizeof(kAdventure));
            if (IsId(id)) parsed.adventures.push_back(id);
            continue;
        }
        if (line.starts_with(std::string(kPublish) + ' ')) {
            const std::string id = line.substr(sizeof(kPublish));
            if (IsId(id) || character_sync::PublishedId(id)) parsed.publish.push_back(id);
            continue;
        }
        Record record;
        if (ReadRecordLine(line, header == kFirstHeader, record)) parsed.records.push_back(std::move(record));
    }
    return parsed;
}

void WriteRecords(std::ostream& out, std::span<const Record> records) {
    for (const Record& record : records) {
        out << record.id << ' ' << record.klass;
        for (const auto& value : record.totals) out << ' ' << (value ? std::to_string(*value) : kUnavailable);
        out << '\n';
    }
}

// Written beside the file, then renamed over it: a reader sees the old file or the new one, never half of one.
template <typename Write>
bool Replace(const std::filesystem::path& file, Write write) {
    const auto pending = std::filesystem::path(file).replace_extension(".tmp");
    std::ofstream out(pending, std::ios::trunc);
    write(out);
    out.close();
    std::error_code error;
    if (out) std::filesystem::rename(pending, file, error);
    if (!out || error) {
        std::filesystem::remove(pending, error);
        return false;
    }
    return true;
}

bool ValidResults(std::span<const Record> results) {
    for (const Record& result : results) {
        if (!(IsId(result.id) || character_sync::PublishedId(result.id)) || !character_sync::ClassWire(result.klass) || !HasData(result.totals)) return false;
        for (const auto& value : result.totals)
            if (value && (*value < 0 || *value > kBatchLimit)) return false;
    }
    return true;
}

} // namespace

std::vector<Record> ReadLocalRecords(const std::filesystem::path& user_dir) {
    auto parsed = ReadFile(user_dir / kFile, {kHeader, kFirstHeader});
    return parsed ? std::move(parsed->records) : std::vector<Record>{};
}

std::vector<Record> MergeCopies(std::vector<Record> records, const std::map<std::string, std::string, std::less<>>& copies) {
    std::vector<Record> merged;
    for (Record& record : records) {
        if (const auto copy = copies.find(record.id); copy != copies.end()) record.id = copy->second;
        const auto known = std::ranges::find(merged, record.id, &Record::id);
        if (known == merged.end() || known->klass != record.klass || !Merge(known->totals, record.totals))
            merged.push_back(std::move(record));
    }
    return merged;
}

Saved AddLocalRecords(const std::filesystem::path& user_dir, std::span<const Record> results, const std::string& adventure) {
    if (!IsId(adventure) || !ValidResults(results)) return Saved::kFailed;
    Parsed parsed = ReadFile(user_dir / kFile, {kHeader, kFirstHeader}).value_or(Parsed{});
    if (std::find(parsed.adventures.begin(), parsed.adventures.end(), adventure) != parsed.adventures.end())
        return Saved::kAlreadySaved;
    std::map<std::string, Record> records;
    for (Record& record : parsed.records) records.emplace(record.id, std::move(record));
    for (const Record& result : results) {
        const auto [it, inserted] = records.emplace(result.id, result);
        if (inserted) continue;
        if (it->second.klass != result.klass || !Merge(it->second.totals, result.totals)) return Saved::kFailed;
    }
    parsed.adventures.push_back(adventure);
    if (parsed.adventures.size() > kKeptAdventures)
        parsed.adventures.erase(parsed.adventures.begin(), parsed.adventures.end() - kKeptAdventures);
    std::vector<Record> merged;
    for (auto& [id, record] : records) merged.push_back(std::move(record));
    const bool written = Replace(user_dir / kFile, [&](std::ostream& out) {
        out << kHeader << '\n';
        WriteRecords(out, merged);
        for (const std::string& id : parsed.adventures) out << kAdventure << ' ' << id << '\n';
    });
    return written ? Saved::kSaved : Saved::kFailed;
}

bool SaveOpenAdventure(const std::filesystem::path& user_dir, const std::string& adventure, std::span<const Record> records,
                       std::span<const std::string> eligible) {
    if (!IsId(adventure) || !ValidResults(records)) return false;
    return Replace(user_dir / kOpenFile, [&](std::ostream& out) {
        out << kOpenHeader << '\n' << kAdventure << ' ' << adventure << '\n';
        for (const std::string& id : eligible) {
            if (IsId(id) || character_sync::PublishedId(id)) out << kPublish << ' ' << id << '\n';
        }
        WriteRecords(out, records);
    });
}

bool RevokeOpenAdventure(const std::filesystem::path& user_dir, const std::string& adventure) {
    const auto parsed = ReadFile(user_dir / kOpenFile, {kOpenHeader});
    if (!parsed || parsed->adventures.size() != 1 || parsed->adventures.front() != adventure || parsed->publish.empty())
        return true;
    if (SaveOpenAdventure(user_dir, adventure, parsed->records)) return true;
    // Records that cannot be rewritten are dropped rather than left eligible.
    ClearOpenAdventure(user_dir);
    std::error_code error;
    return !std::filesystem::exists(user_dir / kOpenFile, error);
}

void ClearOpenAdventure(const std::filesystem::path& user_dir) {
    std::error_code error;
    std::filesystem::remove(user_dir / kOpenFile, error);
}

Saved RecoverOpenAdventure(const std::filesystem::path& user_dir, Recovered* recovered) {
    const auto parsed = ReadFile(user_dir / kOpenFile, {kOpenHeader});
    if (!parsed) {
        ClearOpenAdventure(user_dir);
        return Saved::kNothing;
    }
    if (parsed->adventures.size() != 1 || parsed->records.empty()) {
        ClearOpenAdventure(user_dir);
        return Saved::kNothing;
    }
    const Saved saved = AddLocalRecords(user_dir, parsed->records, parsed->adventures.front());
    if (saved != Saved::kFailed) ClearOpenAdventure(user_dir);
    if (recovered) {
        recovered->adventure = parsed->adventures.front();
        recovered->records = parsed->records;
        for (const Record& record : parsed->records) {
            if (std::ranges::find(parsed->publish, record.id) != parsed->publish.end()) recovered->eligible.push_back(record);
        }
    }
    return saved;
}

namespace {

constexpr char kWaitingFile[] = "combat_statistics_waiting.json";
constexpr size_t kMaxWaiting = 64;

bool WriteWaitingTotals(const std::filesystem::path& user_dir, std::span<const WaitingTotals> waiting) {
    const auto file = user_dir / kWaitingFile;
    std::error_code error;
    if (waiting.empty()) return std::filesystem::remove(file, error) || !error;
    auto list = net::Json::Array();
    for (const WaitingTotals& entry : waiting) {
        auto totals = net::Json::Array();
        for (const auto& value : entry.totals) totals.push(value ? net::Json(*value) : net::Json());
        auto stored = net::Json::Object();
        stored.set("adventure", entry.adventure);
        stored.set("title", entry.title_id);
        stored.set("save", entry.save_dir);
        stored.set("identity", entry.native);
        stored.set("class", entry.klass);
        stored.set("totals", std::move(totals));
        stored.set("eligible", entry.eligible);
        stored.set("campaign", character_sync::StoreCampaign(entry.campaign));
        list.push(std::move(stored));
    }
    auto data = net::Json::Object();
    data.set("version", 1);
    data.set("waiting", std::move(list));
    return Replace(file, [&](std::ostream& out) { out << data.dump(); });
}

struct TotalsFile {
    std::vector<WaitingTotals> waiting;
    bool corrupt = false, newer = false;
};

TotalsFile LoadTotals(const std::filesystem::path& user_dir) {
    TotalsFile file;
    std::ifstream in(user_dir / kWaitingFile, std::ios::binary);
    if (!in) return file;
    const auto data = net::Json::parse(std::string(std::istreambuf_iterator<char>(in), {}));
    if (!data || !data->is_object() || !(*data)["waiting"].is_array()) {
        file.corrupt = true;
        return file;
    }
    const int64_t version = (*data)["version"].as_int();
    if (version != 1) {
        (version > 1 ? file.newer : file.corrupt) = true;
        return file;
    }
    for (const net::Json& stored : (*data)["waiting"].items()) {
        WaitingTotals entry;
        entry.adventure = stored["adventure"].as_string();
        entry.title_id = stored["title"].as_string();
        entry.save_dir = stored["save"].as_string();
        entry.native = stored["identity"].as_string();
        entry.klass = int(stored["class"].as_int(-1));
        const auto& totals = stored["totals"].items();
        for (size_t i = 0; i < kMetricCount && i < totals.size(); ++i)
            if (!totals[i].is_null()) entry.totals[i] = totals[i].as_int();
        entry.eligible = stored["eligible"].as_bool();
        entry.campaign = character_sync::ReadCampaign(stored["campaign"]);
        const Record record{entry.native, entry.klass, entry.totals};
        if (IsId(entry.adventure) && IsId(entry.native) && ValidResults(std::span(&record, 1))) file.waiting.push_back(std::move(entry));
    }
    return file;
}

// The totals of a file this process may rewrite: nullopt when it is of a newer version or cannot be set aside.
std::optional<std::vector<WaitingTotals>> UsableTotals(const std::filesystem::path& user_dir) {
    TotalsFile file = LoadTotals(user_dir);
    if (file.newer || (file.corrupt && !SetDamagedFileAside(user_dir / kWaitingFile, "Combat Statistics"))) return std::nullopt;
    return std::move(file.waiting);
}

bool RemoveWaitingTotals(const std::filesystem::path& user_dir, std::span<const std::string> adventures) {
    return WithCharacterFileLock(user_dir / kWaitingFile, [&] {
        TotalsFile file = LoadTotals(user_dir);
        if (file.corrupt || file.newer) return false;
        std::erase_if(file.waiting, [&](const WaitingTotals& entry) {
            return std::ranges::find(adventures, entry.adventure) != adventures.end();
        });
        return WriteWaitingTotals(user_dir, file.waiting);
    });
}

struct Owner {
    enum { kNamed, kWaiting, kNobody } state = kNobody;
    std::string id;
    bool ambiguous = false;
};

Owner OwnerOf(const CharacterIntegrityReader& reader, const std::string& title_id, const std::string& save_dir,
              const std::string& native, character_sync::Campaign& campaign, bool ended) {
    const auto live = character_sync::LiveCampaign();
    const bool playing = live && live->generation == campaign.generation;
    if (playing) campaign.data_slot = live->data_slot;
    const auto at = reader.Ids().Locate(title_id, save_dir, campaign, native, true);
    if (at.certain()) return {Owner::kNamed, at.characters.front(), false};
    if (playing || (!ended && !live)) return {Owner::kWaiting, {}, false};
    return {Owner::kNobody, {}, !at.characters.empty()};
}

} // namespace

std::vector<WaitingTotals> ReadWaitingTotals(const std::filesystem::path& user_dir) {
    return LoadTotals(user_dir).waiting;
}

bool KeepWaitingTotals(const std::filesystem::path& user_dir, WaitingTotals totals) {
    const Record record{totals.native, totals.klass, totals.totals};
    if (!IsId(totals.adventure) || !IsId(totals.native) || !ValidResults(std::span(&record, 1))) return false;
    return WithCharacterFileLock(user_dir / kWaitingFile, [&] {
        std::optional<std::vector<WaitingTotals>> waiting = UsableTotals(user_dir);
        if (!waiting) return false;
        if (std::ranges::find(*waiting, totals.adventure, &WaitingTotals::adventure) != waiting->end()) return true;
        if (waiting->size() >= kMaxWaiting) return false;
        const auto saves = DiscoverSaves(user_dir, "");
        character_sync::CharacterIds(user_dir, saves).NoteSaved(totals.title_id, totals.save_dir, totals.campaign);
        waiting->push_back(std::move(totals));
        return WriteWaitingTotals(user_dir, *waiting);
    });
}

std::vector<ResolvedTotals> ResolveWaitingTotals(const std::filesystem::path& user_dir, bool ended) {
    std::vector<ResolvedTotals> resolved;
    std::vector<WaitingTotals> waiting;
    WithCharacterFileLock(user_dir / kWaitingFile, [&] {
        waiting = UsableTotals(user_dir).value_or(std::vector<WaitingTotals>{});
        return true;
    });
    if (waiting.empty()) return resolved;
    std::vector<std::string> dropped;
    const auto saves = DiscoverSaves(user_dir, "");
    CharacterIntegrityReader reader(user_dir, saves);
    if (!reader.Ids().ready()) return resolved;
    for (WaitingTotals& entry : waiting) {
        const Owner owner = OwnerOf(reader, entry.title_id, entry.save_dir, entry.native, entry.campaign, ended);
        if (owner.state == Owner::kNobody) {
            std::printf("Combat Statistics: the totals of adventure %.8s were dropped: %s\n", entry.adventure.c_str(),
                        owner.ambiguous ? "their character cannot be told from others" : "their character was never saved");
            dropped.push_back(entry.adventure);
            continue;
        }
        const Record record{owner.id, entry.klass, entry.totals};
        IntegrityUnknown why = IntegrityUnknown::kNone;
        const int integrity = owner.state == Owner::kNamed ? reader.Character({entry.title_id, entry.save_dir}, owner.id, &why) : -1;
        if (owner.state == Owner::kWaiting || IsTemporary(why) ||
            AddLocalRecords(user_dir, std::span(&record, 1), entry.adventure) == Saved::kFailed)
            continue;
        resolved.push_back({entry.adventure, record, entry.eligible && !CharacterIneligibleReason(integrity)});
    }
    if (!dropped.empty() && !RemoveWaitingTotals(user_dir, dropped))
        std::puts("Combat Statistics: combat_statistics_waiting.json could not be written");
    return resolved;
}

bool ForgetWaitingTotals(const std::filesystem::path& user_dir, std::span<const ResolvedTotals> resolved) {
    if (resolved.empty()) return true;
    std::vector<std::string> adventures;
    for (const ResolvedTotals& entry : resolved) adventures.push_back(entry.adventure);
    return RemoveWaitingTotals(user_dir, adventures);
}

namespace {

constexpr char kWaitingStagesFile[] = "stage_results_waiting.json";
constexpr uint64_t kWaitingStageMaxAgeMs = 13ull * 24 * 60 * 60 * 1000;

uint64_t WallClockMs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

std::filesystem::path WaitingStagesPath(const std::filesystem::path& user_dir) {
    return user_dir / kWaitingStagesFile;
}

bool Expired(const WaitingStage& entry, uint64_t now_ms) {
    return entry.held_ms != 0 && now_ms > entry.held_ms && now_ms - entry.held_ms > kWaitingStageMaxAgeMs;
}

bool WriteWaitingStages(const std::filesystem::path& user_dir, std::span<const WaitingStage> waiting) {
    const auto file = user_dir / kWaitingStagesFile;
    std::error_code error;
    if (waiting.empty()) return std::filesystem::remove(file, error) || !error;
    auto list = net::Json::Array();
    for (const WaitingStage& entry : waiting) {
        auto stored = net::Json::Object();
        stored.set("id", entry.result.id);
        stored.set("account", entry.account);
        stored.set("title", entry.title_id);
        stored.set("save", entry.save_dir);
        stored.set("identity", entry.native);
        stored.set("round", entry.result.round);
        stored.set("outcome", int(entry.result.outcome));
        stored.set("class", entry.result.class_index);
        stored.set("level", entry.result.level);
        stored.set("mode", int(entry.result.mode));
        stored.set("flags", int(entry.result.attempt_flags));
        stored.set("held", int64_t(entry.held_ms));
        stored.set("campaign", character_sync::StoreCampaign(entry.campaign));
        list.push(std::move(stored));
    }
    auto data = net::Json::Object();
    data.set("version", 1);
    data.set("waiting", std::move(list));
    return Replace(file, [&](std::ostream& out) { out << data.dump(); });
}

struct StageFile {
    std::vector<WaitingStage> waiting;
    int invalid = 0;
    bool corrupt = false, newer = false;
};

StageFile LoadStages(const std::filesystem::path& user_dir) {
    StageFile file;
    std::vector<WaitingStage>& waiting = file.waiting;
    std::ifstream in(WaitingStagesPath(user_dir), std::ios::binary);
    if (!in) return file;
    const auto data = net::Json::parse(std::string(std::istreambuf_iterator<char>(in), {}));
    if (!data || !data->is_object() || !(*data)["waiting"].is_array()) {
        file.corrupt = true;
        return file;
    }
    const int64_t version = (*data)["version"].as_int();
    if (version != 1) {
        (version > 1 ? file.newer : file.corrupt) = true;
        return file;
    }
    for (const net::Json& stored : (*data)["waiting"].items()) {
        WaitingStage entry;
        entry.account = stored["account"].as_string();
        entry.title_id = stored["title"].as_string();
        entry.save_dir = stored["save"].as_string();
        entry.native = stored["identity"].as_string();
        entry.campaign = character_sync::ReadCampaign(stored["campaign"]);
        const std::string& id = stored["id"].as_string();
        const int64_t outcome = stored["outcome"].as_int(-1), klass = stored["class"].as_int(-1), mode = stored["mode"].as_int(-1);
        const int64_t round = stored["round"].as_int(-1), level = stored["level"].as_int();
        if (!IsId(id) || !IsId(entry.native) || outcome < 0 || outcome > BOSS_BATTLE_STAGE_LEFT || klass < -1 || klass > 5 ||
            mode < 0 || mode > BOSS_BATTLE_TELEMETRY_MODE_ONLINE_COOP || round < 0 || round > 255 || level < 0 || level > 255 ||
            std::ranges::any_of(waiting, [&](const WaitingStage& kept) { return IdOf(kept.result.id) == id; })) {
            ++file.invalid;
            continue;
        }
        entry.held_ms = uint64_t(std::max<int64_t>(stored["held"].as_int(), 0));
        std::snprintf(entry.result.id, sizeof(entry.result.id), "%s", id.c_str());
        entry.result.round = int(round);
        entry.result.outcome = BossBattleStageOutcome(outcome);
        entry.result.class_index = int(klass);
        entry.result.level = int(level);
        entry.result.mode = BossBattleTelemetryMode(mode);
        entry.result.save_integrity = -1;
        entry.result.attempt_flags = unsigned(stored["flags"].as_int());
        waiting.push_back(std::move(entry));
    }
    return file;
}

// The entries of a file this process may rewrite: nullopt when it is of a newer version or cannot be set aside.
std::optional<StageFile> UsableStages(const std::filesystem::path& user_dir, uint64_t now_ms) {
    StageFile file = LoadStages(user_dir);
    if (file.newer || (file.corrupt && !SetDamagedFileAside(WaitingStagesPath(user_dir), "Boss Battle Telemetry"))) return std::nullopt;
    if (file.corrupt) return StageFile{};
    const size_t before = file.waiting.size();
    std::erase_if(file.waiting, [&](const WaitingStage& entry) { return Expired(entry, now_ms); });
    if (const size_t dropped = before - file.waiting.size())
        std::printf("Boss Battle Telemetry: %zu waiting stage result(s) were dropped: older than 13 days\n", dropped);
    for (WaitingStage& entry : file.waiting)
        if (entry.held_ms == 0) entry.held_ms = now_ms;
    return file;
}

} // namespace

std::vector<WaitingStage> ReadWaitingStages(const std::filesystem::path& user_dir) {
    return LoadStages(user_dir).waiting;
}

const char* StageRefusalText(StageRefusal why) {
    switch (why) {
    case StageRefusal::kNone: return "kept";
    case StageRefusal::kNotWritten: return "stage_results_waiting.json is busy or could not be written";
    case StageRefusal::kFull: return "too many results are waiting for a save already";
    case StageRefusal::kUnusable: return "stage_results_waiting.json is of a newer version or damaged";
    case StageRefusal::kInvalid: return "the result has no valid identity";
    }
    return "unknown";
}

bool KeepWaitingStage(const std::filesystem::path& user_dir, WaitingStage stage, uint64_t now_ms, StageRefusal* why,
                      std::chrono::milliseconds wait) {
    StageRefusal refusal = StageRefusal::kInvalid;
    const auto refused = [&](StageRefusal reason) {
        refusal = reason;
        return false;
    };
    const auto done = [&](bool kept) {
        if (why) *why = kept ? StageRefusal::kNone : refusal;
        return kept;
    };
    if (!IsId(IdOf(stage.result.id)) || !IsId(stage.native)) return done(false);
    if (!now_ms) now_ms = WallClockMs();
    if (!stage.held_ms) stage.held_ms = now_ms;
    refusal = StageRefusal::kNotWritten;
    return done(WithCharacterFileLock(WaitingStagesPath(user_dir), [&] {
        std::optional<StageFile> file = UsableStages(user_dir, now_ms);
        if (!file) return refused(StageRefusal::kUnusable);
        std::vector<WaitingStage>& waiting = file->waiting;
        if (std::ranges::any_of(waiting, [&](const WaitingStage& kept) { return IdOf(kept.result.id) == IdOf(stage.result.id); })) return true;
        if (waiting.size() >= kMaxWaiting) return refused(StageRefusal::kFull);
        const auto saves = DiscoverSaves(user_dir, "");
        character_sync::CharacterIds(user_dir, saves).NoteSaved(stage.title_id, stage.save_dir, stage.campaign);
        waiting.push_back(std::move(stage));
        return WriteWaitingStages(user_dir, waiting);
    }, wait));
}

bool StageKeeper::Keep(WaitingStage stage, uint64_t now_ms) {
    StageRefusal why = StageRefusal::kNone;
    const std::string id(IdOf(stage.result.id)), native = stage.native;
    if (!stage.held_ms) stage.held_ms = now_ms ? now_ms : WallClockMs();
    const std::lock_guard hold(mutex_);
    if (std::ranges::any_of(unwritten_, [&](const WaitingStage& kept) { return IdOf(kept.result.id) == id; })) return true;
    const bool written = KeepWaitingStage(user_dir_, stage, now_ms, &why, {});
    if (!written && why == StageRefusal::kNotWritten) {
        if (unwritten_.size() < kMaxInMemory) {
            unwritten_.push_back(std::move(stage));
            std::printf("Boss Battle Telemetry: stage %.8s waits in memory: %s\n", id.c_str(), StageRefusalText(why));
            return true;
        }
        why = StageRefusal::kFull;
    }
    if (written) std::printf("Boss Battle Telemetry: stage %.8s waits for the save to name character %.8s\n", id.c_str(), native.c_str());
    else std::printf("Boss Battle Telemetry: stage %.8s could not wait for the save (%s); it is sent without a character and does not rank\n",
                     id.c_str(), StageRefusalText(why));
    return written;
}

std::vector<BossBattleTelemetryStage> StageKeeper::Retry(bool last, uint64_t now_ms) {
    const std::lock_guard hold(mutex_);
    std::vector<BossBattleTelemetryStage> refused;
    std::erase_if(unwritten_, [&](const WaitingStage& stage) {
        StageRefusal why = StageRefusal::kNone;
        if (KeepWaitingStage(user_dir_, stage, now_ms, &why, last ? kCharacterFileWait : std::chrono::milliseconds{})) return true;
        if (why == StageRefusal::kNotWritten && !last) return false;
        std::printf("Boss Battle Telemetry: stage %.8s could not wait for the save (%s); it is sent without a character and does not rank\n",
                    stage.result.id, StageRefusalText(why));
        refused.push_back(stage.result);
        return true;
    });
    return refused;
}

size_t StageKeeper::in_memory() const {
    const std::lock_guard hold(mutex_);
    return unwritten_.size();
}

ResolvedStages ResolveWaitingStages(const std::filesystem::path& user_dir, const std::string& account, bool ended,
                                    uint64_t now_ms) {
    ResolvedStages resolved;
    if (!now_ms) now_ms = WallClockMs();
    std::vector<WaitingStage> waiting;
    const bool read = WithCharacterFileLock(WaitingStagesPath(user_dir), [&] {
        const StageFile stored = LoadStages(user_dir);
        std::optional<StageFile> file = UsableStages(user_dir, now_ms);
        if (!file) return false;
        const bool changed = file->waiting.size() != stored.waiting.size() || stored.invalid || stored.corrupt ||
                             std::ranges::any_of(stored.waiting, [](const WaitingStage& entry) { return entry.held_ms == 0; });
        if (changed && !WriteWaitingStages(user_dir, file->waiting))
            std::puts("Boss Battle Telemetry: stage_results_waiting.json could not be written");
        waiting = std::move(file->waiting);
        return true;
    });
    if (!read) return resolved;
    std::erase_if(waiting, [&](const WaitingStage& entry) { return entry.account != account; });
    if (waiting.empty()) return resolved;
    const auto saves = DiscoverSaves(user_dir, "");
    CharacterIntegrityReader reader(user_dir, saves);
    if (!reader.Ids().ready()) return resolved;
    for (WaitingStage& entry : waiting) {
        const Owner owner = OwnerOf(reader, entry.title_id, entry.save_dir, entry.native, entry.campaign, ended);
        if (owner.state == Owner::kWaiting) continue;
        if (owner.state == Owner::kNobody) {
            resolved.unnamed.push_back(entry.result);
            continue;
        }
        IntegrityUnknown why = IntegrityUnknown::kNone;
        entry.result.save_integrity = reader.Character({entry.title_id, entry.save_dir}, owner.id, &why);
        if (!IsTemporary(why)) resolved.named.push_back(entry.result);
    }
    return resolved;
}

bool ForgetWaitingStages(const std::filesystem::path& user_dir, const ResolvedStages& resolved) {
    if (resolved.empty()) return true;
    return WithCharacterFileLock(WaitingStagesPath(user_dir), [&] {
        const StageFile file = LoadStages(user_dir);
        if (file.corrupt || file.newer) return false;
        std::vector<WaitingStage> waiting = file.waiting;
        std::erase_if(waiting, [&](const WaitingStage& entry) {
            const auto same = [&](const BossBattleTelemetryStage& stage) { return IdOf(stage.id) == IdOf(entry.result.id); };
            return std::ranges::any_of(resolved.named, same) || std::ranges::any_of(resolved.unnamed, same);
        });
        return WriteWaitingStages(user_dir, waiting);
    });
}

void DiscardWaitingStages(const std::filesystem::path& user_dir) {
    std::error_code error;
    std::filesystem::remove(user_dir / kWaitingStagesFile, error);
}

net::Json BatchOf(std::span<const Record> records, const std::string& id) {
    auto characters = net::Json::Array();
    for (const Record& record : records) {
        auto character = net::Json::Object();
        character.set("id", record.id);
        character.set("class", character_sync::ClassWire(record.klass));
        for (const Metric metric : kMetrics) character.set(MetricWire(metric), std::to_string(At(record.totals, metric).value_or(0)));
        characters.push(std::move(character));
    }
    auto batch = net::Json::Object();
    batch.set("id", id);
    batch.set("kind", "combat");
    batch.set("format", 2);
    batch.set("integrity", 0);
    batch.set("attempt_flags", 0);
    batch.set("characters", std::move(characters));
    return batch;
}

} // namespace dcp::combat
