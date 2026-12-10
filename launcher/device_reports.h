// Share Device Diagnostics delivery (Android): the game screen's run reports, which the launcher queued as files, sent to
// the lobby's `device.report` over a sign-in that is never online. Reports carry no account, address or identifier.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "net/json.h"

namespace dcp::device_reports {

using net::Json;

inline constexpr int kFormat = 1;
// Relative to the app's files folder; the Java side (DeviceReport.java) writes here.
inline constexpr char kPendingDir[] = "telemetry/pending";
inline constexpr size_t kBatchMax = 10;
inline constexpr size_t kPendingMax = 50;
inline constexpr uintmax_t kFileMaxBytes = 8192;
// Under the lobby's REPORT_MAX_AGE_MS (14 days), so a duplicate is never refused as expired instead.
inline constexpr uint64_t kMaxAgeMs = 13ull * 24 * 3600 * 1000;

struct Pending {
    std::filesystem::path file;
    std::string id;
    uint64_t created_ms = 0;
    Json report;
};

// "<32 hex>.json", or its ".tmp" while being written: the only names this module ever removes.
bool IsReportName(const std::string& name);
// The queued reports, oldest first; unreadable, malformed and expired ones are removed, and the oldest beyond kPendingMax.
std::vector<Pending> ReadPending(const std::filesystem::path& dir, uint64_t now_ms);
// Removes every queued report: sharing was turned off. Returns how many.
size_t DiscardPending(const std::filesystem::path& dir);
// The report as `device.report` takes it: age instead of the creation time, this build's version, the consent stamp.
Json WireReport(const Pending& pending, uint64_t now_ms, const std::string& version);

struct Delivery {
    enum class Kind { kAnswered, kUnsupported, kLimited, kFailed } kind = Kind::kFailed;
    std::string error;
    struct Result {
        std::string id, status, reason;
    };
    std::vector<Result> results;
};
using Transport = std::function<Delivery(const std::vector<Json>& reports)>;

struct Summary {
    size_t sent = 0, refused = 0, waiting = 0;
    Delivery::Kind last = Delivery::Kind::kAnswered;
};
// One pass: batches of kBatchMax until the queue is empty or the lobby cannot take more; a report the lobby answered
// for (accepted, duplicate or rejected) is removed, so a run is never counted twice and a refused one never retried.
Summary DeliverPending(const std::filesystem::path& dir, const Transport& transport, const std::string& version,
                       uint64_t now_ms);

// The launcher's start: discards the queue with sharing off, otherwise sends it on a background thread.
void StartDelivery(const std::filesystem::path& files_dir, const std::filesystem::path& settings_file,
                   const std::filesystem::path& user_dir);

} // namespace dcp::device_reports
