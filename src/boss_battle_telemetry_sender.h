// Delivery of Boss Battle results (boss_battle_telemetry.h): a small file-backed queue and a worker thread that sends it
// to the lobby's `boss.report` over its own sign-in (presence false: never online, no room, no lobby listing). The game
// thread only appends to an in-memory inbox.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "boss_battle_telemetry.h"
#include "net/json.h"

namespace dcp::boss_telemetry {

using net::Json;

inline constexpr char kQueueFile[] = "boss_battle_telemetry.dat";
inline constexpr size_t kQueueMax = 200;
inline constexpr size_t kBatchMax = 20;
// Under the lobby's EVENT_MAX_AGE_MS (14 days), so a result the lobby deduplicates is never refused as too old instead.
inline constexpr uint64_t kMaxAgeMs = 13ull * 24 * 3600 * 1000;
inline constexpr uint64_t kRetryFirstMs = 30'000;
inline constexpr uint64_t kRetryMaxMs = 30 * 60'000;

Json AttemptJson(const BossBattleTelemetryAttempt& attempt, const std::string& version);
Json RunJson(const BossBattleTelemetryRun& run, const std::string& version);
Json StageJson(const BossBattleTelemetryStage& stage, const std::string& version);
// `grade` is the trophy service's (0 unknown, 1 Platinum .. 4 Bronze); `trophies` the set's count, 0 when unreadable.
Json TrophyJson(const std::string& id, const std::string& np, int trophy, int grade, int save_integrity, unsigned attempt_flags,
                const std::string& version);
Json TrophySetJson(const std::string& id, const std::string& np, int trophies, int save_integrity, const std::string& version);

// What the player agreed to when a result was recorded, stamped on it: `share` for the community statistics (Share Boss
// Battle Statistics), `publish` for the public leaderboards (Online Play on and the Leaderboards notice confirmed).
// Neither is ever widened later: a result recorded without publication stays unpublished.
struct Consent {
    bool share = true;
    bool publish = false;
};
void Stamp(Json& event, const Consent& consent, int frames_per_tick);
// Without statistics only an eligible win or a Fight All run is worth sending: nothing else can rank.
bool Wanted(const Json& event, const Consent& consent);
// The event as `consent` still allows it, or false when nothing is left to send.
bool Narrow(Json& event, const Consent& consent);

// What is waiting: results to deliver, and the open attempt of a fight in progress, which a crash leaves behind and the
// next start reports as interrupted. Everything belongs to one account.
class Queue {
public:
    struct Entry {
        bool open = false;
        uint64_t recorded_ms = 0;
        Json event; // without age_ms, added at delivery
    };

    Queue(std::filesystem::path file, uint64_t account);
    // Reads the file: another account's or an unreadable file is discarded, expired results dropped, open attempts turned
    // into interrupted results, and every result narrowed to what `consent` still allows. Returns what was dropped.
    size_t Load(uint64_t now_ms, const Consent& consent = {});
    bool Save() const;
    void Open(Json event, uint64_t now_ms);
    void Finish(Json event, uint64_t now_ms);
    // Up to kBatchMax finished results with their age; expired ones are dropped first.
    std::vector<Json> Batch(uint64_t now_ms);
    void Remove(const std::string& id);
    size_t Pending() const;
    const std::deque<Entry>& entries() const { return entries_; }

private:
    void Trim();
    std::filesystem::path file_;
    uint64_t account_;
    std::deque<Entry> entries_;
};

// One delivery attempt's answer: every id the lobby answered for, with its status ("accepted", "duplicate",
// "rejected") and reason.
struct Delivery {
    enum class Kind { kAnswered, kUnsupported, kLimited, kFailed } kind = Kind::kFailed;
    std::string error;
    struct Result {
        std::string id, status, reason;
    };
    std::vector<Result> results;
};
using Transport = std::function<Delivery(const std::vector<Json>& events)>;

// The queue's owner. Step() is one turn of the worker: take the inbox, persist, and deliver when the retry time allows.
class Sender {
public:
    Sender(Queue queue, Transport transport, std::string version, std::function<uint64_t()> now_ms, Consent consent = {});
    ~Sender();
    void Started(const BossBattleTelemetryAttempt& attempt);
    void Finished(const BossBattleTelemetryAttempt& attempt);
    void RunFinished(const BossBattleTelemetryRun& run);
    // Leaderboards-only events (a stage end, a trophy, the trophy set): queued only with `publish`.
    void Publish(Json event);
    // A stage end the hold keeps is not queued: its keeper hands it to PublishStage once its character is known.
    using StageHold = std::function<bool(const BossBattleTelemetryStage&)>;
    void SetStageHold(StageHold hold) { stage_hold_ = std::move(hold); }
    void StageFinished(const BossBattleTelemetryStage& stage);
    void PublishStage(BossBattleTelemetryStage stage);
    // Moves what was published into the queue file; false when the file could not be written.
    bool Settle();
    void Step();
    void StartThread();
    uint64_t next_try_ms() const { return next_try_ms_; }
    const std::string& version() const { return version_; }
    size_t pending() const;
    Queue& queue() { return queue_; }

private:
    struct Inbox {
        bool open;
        Json event;
    };
    bool Store(uint64_t now);
    void Deliver(uint64_t now);
    void Run();
    void Take(bool open, Json event);

    Queue queue_;
    Transport transport_;
    std::string version_;
    std::function<uint64_t()> now_ms_;
    StageHold stage_hold_; // game thread only
    Consent consent_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<Inbox> inbox_;
    uint64_t next_try_ms_ = 0, retry_ms_ = 0;
    bool stopping_ = false;
    std::thread thread_;
};

// Wires the sender to boss_battle_telemetry.h's sink; null stops it (the events are no longer built).
void Install(std::shared_ptr<Sender> sender);
// A fresh 32-hex event id.
std::string NewEventId();

} // namespace dcp::boss_telemetry
