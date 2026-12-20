#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "boss_battle_telemetry.h"
#include "character_sync.h"
#include "net/json.h"

namespace dcp::combat {

// The most one adventure may add to one metric of one character; the Worker refuses more.
inline constexpr int64_t kBatchLimit = 1'000'000'000;

enum class Metric { kTotalDamage, kHighestHit, kEnemiesDefeated, kCriticalHits, kDamageTaken };
inline constexpr size_t kMetricCount = 5;
inline constexpr std::array<Metric, kMetricCount> kMetrics = {Metric::kTotalDamage, Metric::kHighestHit,
                                                             Metric::kEnemiesDefeated, Metric::kCriticalHits,
                                                             Metric::kDamageTaken};
const char* MetricWire(Metric metric);
const char* MetricLabel(Metric metric);
// Highest Hit keeps the largest value; every other metric adds up.
constexpr bool IsMaximum(Metric metric) { return metric == Metric::kHighestHit; }

// nullopt is a metric the record has no data for, which is not the same as 0.
using Totals = std::array<std::optional<int64_t>, kMetricCount>;

struct Record {
    std::string id;
    int klass = -1;
    Totals totals{};
};

std::vector<Record> DistinctResolvedRecords(std::span<const Record> candidates);

// What becomes of a fighter's totals: recorded under the id it has now, kept until its save names it, or dropped because
// its id changed during the adventure.
enum class TotalsOwner { kNamed, kWaiting, kConflicting };
TotalsOwner OwnerOfTotals(const std::string& published, const character_sync::RuntimeIdentity& identity);

constexpr std::optional<int64_t>& At(Totals& totals, Metric metric) { return totals[size_t(metric)]; }
constexpr const std::optional<int64_t>& At(const Totals& totals, Metric metric) { return totals[size_t(metric)]; }

// The game's scene states an adventure follows: town and the Inn are round 9; act 5 is a stage's end.
inline constexpr int kTownRound = 9;
inline constexpr int kStageEndAct = 5;
enum class SceneStep { kNone, kOpen, kContinue, kFinishStage, kFinishTown, kFinishTitle };
// One scene frame: act -1 is the title. An adventure opens on a stage frame and closes once, at the first frame that ends it.
SceneStep StepOf(int act, int round, bool open, bool seats);

enum class StageEnd { kNone, kCleared, kFailed, kLeft };
const char* StageEndText(StageEnd end);
// The game's stage-end kinds: the ones it records as a clear, and its game over.
StageEnd StageEndOf(int end_kind);

// An incomplete interval or a cheat invalidates the interval. Each record has its own identity and integrity checks.
struct Adventure {
    bool publishing = false, incomplete = false, cheats_now = false;
    bool remote_incomplete = false;
    unsigned cheat_epoch_start = 0, cheat_epoch_end = 0;
};
// nullptr when the interval may rank; otherwise the first reason it may not, in words.
const char* IneligibleReason(const Adventure& a);
// nullptr when the character's own integrity (CharacterIntegrityReader) is clean.
const char* CharacterIneligibleReason(int integrity);
inline bool Eligible(const Adventure& a, int integrity) {
    return !IneligibleReason(a) && !CharacterIneligibleReason(integrity);
}
// The save integrity flags (cheats used, Gameplay Editor changes) in words.
std::string IntegrityText(int integrity);

// false when a sum would leave int64_t, which leaves `into` unchanged.
bool Merge(Totals& into, const Totals& add);
// A wire amount: a decimal string of 0..INT64_MAX without sign, spaces or leading zeros.
std::optional<int64_t> ParseAmount(std::string_view text);
std::vector<Record> ReadLocalRecords(const std::filesystem::path& user_dir);
// The records kept under a copy's own id join the character's: one row per character.
std::vector<Record> MergeCopies(std::vector<Record> records, const std::map<std::string, std::string, std::less<>>& copies);
enum class Saved { kNothing, kSaved, kAlreadySaved, kFailed };
// Adds one adventure's records once: `adventure` (32 hex) is remembered, so saving it again changes nothing.
Saved AddLocalRecords(const std::filesystem::path& user_dir, std::span<const Record> results, const std::string& adventure);
// The adventure still being played, kept so a game closed mid-stage loses no more than the last checkpoint.
// `eligible` names the characters whose totals so far may rank.
bool SaveOpenAdventure(const std::filesystem::path& user_dir, const std::string& adventure, std::span<const Record> records,
                       std::span<const std::string> eligible = {});
void ClearOpenAdventure(const std::filesystem::path& user_dir);
// The adventure stopped being eligible: its checkpoint keeps the records for the local totals and names no character to
// rank. true when the file names none now (or holds another adventure).
bool RevokeOpenAdventure(const std::filesystem::path& user_dir, const std::string& adventure);
struct Recovered {
    std::string adventure;
    std::vector<Record> records, eligible;
};
// A checkpoint the last run left: added to the local records (once) and removed.
Saved RecoverOpenAdventure(const std::filesystem::path& user_dir, Recovered* recovered);
// One character's totals in an adventure that ended before a save named the character. They stay out of every record, and
// are never sent, until its campaign's save names it.
struct WaitingTotals {
    std::string adventure; // the id its batch will have, its own
    std::string title_id, save_dir, native;
    int klass = -1;
    Totals totals{};
    bool eligible = false; // the adventure may rank
    character_sync::Campaign campaign;
};
// Also notes which DATA slots the container holds now. false when the file cannot be used or is full. Keeping the same
// adventure again changes nothing. An unreadable file is moved to .bad[n]; one of a newer version is left alone.
bool KeepWaitingTotals(const std::filesystem::path& user_dir, WaitingTotals totals);
std::vector<WaitingTotals> ReadWaitingTotals(const std::filesystem::path& user_dir);
struct ResolvedTotals {
    std::string adventure;
    Record record;
    bool eligible = false; // and the character is clean
};
// Adds the totals whose character is saved now to the local records, once, and returns them. Those of a campaign this
// process no longer plays (every one with `ended`) that its save does not name are dropped.
std::vector<ResolvedTotals> ResolveWaitingTotals(const std::filesystem::path& user_dir, bool ended);
// Once the returned totals were handed to the sender.
bool ForgetWaitingTotals(const std::filesystem::path& user_dir, std::span<const ResolvedTotals> resolved);
// A stage result of a character no save named yet, kept like the totals above and sent once under the id it already has.
struct WaitingStage {
    std::string account; // the online account it was played with
    std::string title_id, save_dir, native;
    character_sync::Campaign campaign;
    BossBattleTelemetryStage result{};
    uint64_t held_ms = 0; // wall clock when it was kept; results older than 13 days are dropped
};
enum class StageRefusal { kNone, kNotWritten, kFull, kUnusable, kInvalid };
const char* StageRefusalText(StageRefusal why);
// false when the file cannot be used or is full, with the reason in `why`. Keeping the same id again changes nothing.
// `now_ms` is the wall clock; 0 reads it. `wait` is how long a busy file is waited for.
bool KeepWaitingStage(const std::filesystem::path& user_dir, WaitingStage stage, uint64_t now_ms = 0, StageRefusal* why = nullptr,
                      std::chrono::milliseconds wait = kCharacterFileWait);
// The stages of the game process that wait for a save. One the file cannot take for now (busy, or not written) stays in
// memory and is tried again; one it never takes is refused, and the caller sends it at once, unranked.
class StageKeeper {
public:
    explicit StageKeeper(std::filesystem::path user_dir) : user_dir_(std::move(user_dir)) {}
    bool Keep(WaitingStage stage, uint64_t now_ms = 0);
    // Tries the stages in memory again. Returns the ones refused for good; with `last`, which alone waits for a busy file,
    // every one the file did not take.
    std::vector<BossBattleTelemetryStage> Retry(bool last, uint64_t now_ms = 0);
    size_t in_memory() const;

private:
    static constexpr size_t kMaxInMemory = 16;
    std::filesystem::path user_dir_;
    mutable std::mutex mutex_;
    std::vector<WaitingStage> unwritten_;
};
std::vector<WaitingStage> ReadWaitingStages(const std::filesystem::path& user_dir);
struct ResolvedStages {
    std::vector<BossBattleTelemetryStage> named;   // save_integrity is the character's own
    std::vector<BossBattleTelemetryStage> unnamed; // no character can be told anymore: save_integrity stays unknown
    bool empty() const { return named.empty() && unnamed.empty(); }
};
// Like ResolveWaitingTotals. Another account's results stay for it. An unreadable file is moved to
// stage_results_waiting.json.bad[n]; one of a newer version is left alone.
ResolvedStages ResolveWaitingStages(const std::filesystem::path& user_dir, const std::string& account, bool ended,
                                    uint64_t now_ms = 0);
// Once the returned results were handed to the sender.
bool ForgetWaitingStages(const std::filesystem::path& user_dir, const ResolvedStages& resolved);
void DiscardWaitingStages(const std::filesystem::path& user_dir);

// One adventure's `leaderboards.combat` event (format 2), every amount a decimal string.
net::Json BatchOf(std::span<const Record> records, const std::string& id);

} // namespace dcp::combat
