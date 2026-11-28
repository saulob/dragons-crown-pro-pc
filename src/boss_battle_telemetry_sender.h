// Delivery of shared Boss Battle results (boss_battle_telemetry.h): a small file-backed queue and a worker thread that
// sends it to the lobby's `boss.report` over its own statistics-only sign-in (presence false: never online, no room,
// no lobby listing). The game thread only appends to an in-memory inbox.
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
    // into interrupted results. Returns what was dropped, for the log.
    size_t Load(uint64_t now_ms);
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
    Sender(Queue queue, Transport transport, std::string version, std::function<uint64_t()> now_ms);
    ~Sender();
    void Started(const BossBattleTelemetryAttempt& attempt);
    void Finished(const BossBattleTelemetryAttempt& attempt);
    void RunFinished(const BossBattleTelemetryRun& run);
    void Step();
    void StartThread();
    uint64_t next_try_ms() const { return next_try_ms_; }
    size_t pending() const;
    Queue& queue() { return queue_; }

private:
    struct Inbox {
        bool open;
        Json event;
    };
    void Deliver(uint64_t now);
    void Run();

    Queue queue_;
    Transport transport_;
    std::string version_;
    std::function<uint64_t()> now_ms_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<Inbox> inbox_;
    uint64_t next_try_ms_ = 0, retry_ms_ = 0;
    bool stopping_ = false;
    std::thread thread_;
};

// Wires the sender to boss_battle_telemetry.h's sink; null stops it (the events are no longer built).
void Install(std::shared_ptr<Sender> sender);

} // namespace dcp::boss_telemetry
