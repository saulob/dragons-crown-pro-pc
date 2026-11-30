#include "combat_records.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <sstream>

#include "character_sync.h"

namespace dcp::combat {

std::vector<Record> DistinctResolvedRecords(std::span<const Record> candidates) {
    std::vector<Record> records;
    for (const auto& candidate : candidates) {
        if (!candidate.id.empty() && std::ranges::count(candidates, candidate.id, &Record::id) == 1)
            records.push_back(candidate);
    }
    return records;
}
namespace {

constexpr char kFile[] = "combat_statistics.txt";
constexpr char kHeader[] = "DCPCOMBAT 2";
constexpr char kFirstHeader[] = "DCPCOMBAT 1";
constexpr char kUnavailable[] = "-";

bool IsId(std::string_view id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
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
