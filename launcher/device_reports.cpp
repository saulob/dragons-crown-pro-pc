#include "device_reports.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>

#include "dcp_launcher.h"
#include "net/identity.h"
#include "net/lobby_link.h"
#include "net/online_version.h"
#include "online_settings.h"
#include "utf8.h"

namespace dcp::device_reports {

namespace fs = std::filesystem;

namespace {

constexpr char kSuffix[] = ".json";
constexpr char kTempSuffix[] = ".json.tmp";
constexpr const char* kSections[] = {"device", "graphics", "game", "session"};

bool IsHex32(const std::string& text) {
    return text.size() == 32 && std::all_of(text.begin(), text.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

bool EndsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

void RemoveReport(const fs::path& file) {
    if (!IsReportName(Utf8(file.filename()))) return;
    std::error_code error;
    fs::remove(file, error);
}

std::optional<Pending> ReadOne(const fs::path& file) {
    std::error_code error;
    const uintmax_t size = fs::file_size(file, error);
    if (error || size == 0 || size > kFileMaxBytes) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::optional<Json> report = Json::parse(text, 8);
    if (!report || !report->is_object()) return std::nullopt;
    const std::string name = Utf8(file.filename());
    const std::string id = name.substr(0, 32);
    if ((*report)["id"].as_string() != id || (*report)["format"].as_int() != kFormat || !(*report)["session"].is_object())
        return std::nullopt;
    const int64_t created = (*report)["created_ms"].as_int(-1);
    if (created <= 0) return std::nullopt;
    return Pending{file, id, uint64_t(created), std::move(*report)};
}

} // namespace

bool IsReportName(const std::string& name) {
    if (EndsWith(name, kTempSuffix)) return name.size() == 32 + sizeof(kTempSuffix) - 1 && IsHex32(name.substr(0, 32));
    return EndsWith(name, kSuffix) && name.size() == 32 + sizeof(kSuffix) - 1 && IsHex32(name.substr(0, 32));
}

std::vector<Pending> ReadPending(const fs::path& dir, uint64_t now_ms) {
    std::vector<Pending> out;
    std::error_code error;
    if (dir.empty() || !fs::is_directory(dir, error)) return out;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
        const std::string name = Utf8(it->path().filename());
        if (!IsReportName(name) || !it->is_regular_file(error)) continue;
        if (EndsWith(name, kTempSuffix)) {
            RemoveReport(it->path());
            continue;
        }
        std::optional<Pending> pending = ReadOne(it->path());
        if (!pending || pending->created_ms > now_ms + 24 * 3600 * 1000ull || now_ms - std::min(now_ms, pending->created_ms) > kMaxAgeMs) {
            RemoveReport(it->path());
            continue;
        }
        out.push_back(std::move(*pending));
    }
    std::sort(out.begin(), out.end(), [](const Pending& a, const Pending& b) {
        return a.created_ms != b.created_ms ? a.created_ms < b.created_ms : a.id < b.id;
    });
    if (out.size() > kPendingMax) {
        for (size_t i = 0; i < out.size() - kPendingMax; ++i) RemoveReport(out[i].file);
        out.erase(out.begin(), out.end() - kPendingMax);
    }
    return out;
}

size_t DiscardPending(const fs::path& dir) {
    size_t removed = 0;
    std::error_code error;
    if (dir.empty() || !fs::is_directory(dir, error)) return 0;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error))
        if (IsReportName(Utf8(it->path().filename())) && it->is_regular_file(error)) files.push_back(it->path());
    for (const fs::path& file : files) {
        std::error_code remove_error;
        if (fs::remove(file, remove_error)) ++removed;
    }
    return removed;
}

Json WireReport(const Pending& pending, uint64_t now_ms, const std::string& version) {
    Json out = Json::Object();
    out.set("id", pending.id);
    out.set("format", kFormat);
    out.set("age_ms", int64_t(now_ms - std::min(now_ms, pending.created_ms)));
    out.set("version", version);
    out.set("share", true);
    for (const char* section : kSections)
        if (pending.report[section].is_object()) out.set(section, pending.report[section]);
    return out;
}

Summary DeliverPending(const fs::path& dir, const Transport& transport, const std::string& version, uint64_t now_ms) {
    Summary summary;
    std::vector<Pending> pending = ReadPending(dir, now_ms);
    size_t next = 0;
    while (next < pending.size()) {
        const size_t count = std::min(kBatchMax, pending.size() - next);
        std::vector<Json> batch;
        for (size_t i = next; i < next + count; ++i) batch.push_back(WireReport(pending[i], now_ms, version));
        const Delivery delivery = transport(batch);
        summary.last = delivery.kind;
        if (delivery.kind != Delivery::Kind::kAnswered) break;
        size_t answered = 0;
        for (size_t i = next; i < next + count; ++i) {
            const auto result = std::find_if(delivery.results.begin(), delivery.results.end(),
                                             [&](const Delivery::Result& r) { return r.id == pending[i].id; });
            if (result == delivery.results.end()) continue;
            ++answered;
            if (result->status == "accepted" || result->status == "duplicate") ++summary.sent;
            else ++summary.refused;
            RemoveReport(pending[i].file);
            pending[i].file.clear();
        }
        next += count;
        if (answered == 0) break;
    }
    for (const Pending& p : pending)
        if (!p.file.empty()) ++summary.waiting;
    return summary;
}

namespace {

Delivery Send(const std::string& url, const Json& hello, const std::vector<Json>& reports) {
    Delivery out;
    net::LobbySession session;
    Json reply;
    if (!session.open(url, hello, &reply, &out.error)) return out;
    if (reply["capabilities"]["device_diagnostics"].as_int() < kFormat) {
        session.close();
        out.kind = Delivery::Kind::kUnsupported;
        return out;
    }
    Json list = Json::Array();
    for (const Json& report : reports) list.push(report);
    Json body = Json::Object();
    body.set("reports", std::move(list));
    std::string code;
    const std::optional<Json> answer = session.call("device.report", std::move(body), &code);
    session.close();
    if (!answer) {
        out.kind = code == "limit" ? Delivery::Kind::kLimited : Delivery::Kind::kFailed;
        out.error = "the lobby answered " + code;
        return out;
    }
    out.kind = Delivery::Kind::kAnswered;
    for (const Json& result : (*answer)["results"].items())
        if (result["id"].is_string())
            out.results.push_back({result["id"].as_string(), result["status"].as_string(), result["reason"].as_string()});
    return out;
}

uint64_t NowMs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count());
}

void DeliverOnce(const fs::path& dir, const fs::path& settings_file, const fs::path& user_dir) {
    if (!dcp_share_device_diagnostics(Utf8(settings_file).c_str())) {
        if (const size_t removed = DiscardPending(dir))
            std::printf("Device diagnostics: skipped, sharing is off; %zu waiting report(s) discarded\n", removed);
        return;
    }
    if (ReadPending(dir, NowMs()).empty()) return;
    net::OnlineConfig config = ReadOnlineConfig(settings_file);
    net::apply_environment(config);
    const net::Identity identity = net::load_identity(user_dir);
    if (!identity.ok() || config.lobby.empty()) {
        std::printf("Device diagnostics: reports deferred (%s)\n", identity.ok() ? "no lobby address" : identity.error.c_str());
        return;
    }
    const Json hello = net::hello_body(identity, net::online_name(config.name), net::kOnlineGame, false);
    const Summary summary = DeliverPending(
        dir, [&](const std::vector<Json>& reports) { return Send(config.lobby, hello, reports); }, net::port_version(), NowMs());
    std::printf("Device diagnostics: %zu report(s) accepted, %zu refused, %zu deferred%s\n", summary.sent, summary.refused,
                summary.waiting, summary.last == Delivery::Kind::kAnswered ? "" : " (the lobby could not take them now)");
}

std::mutex g_lock;
bool g_running = false;
bool g_again = false;

} // namespace

void StartDelivery(const fs::path& files_dir, const fs::path& settings_file, const fs::path& user_dir) {
    if (files_dir.empty()) return;
    {
        // One pass at a time; a request during a pass runs one more after it, so a report queued meanwhile is not left.
        std::scoped_lock lock(g_lock);
        if (g_running) {
            g_again = true;
            return;
        }
        g_running = true;
        g_again = false;
    }
    std::thread([dir = files_dir / kPendingDir, settings_file, user_dir] {
        for (;;) {
            DeliverOnce(dir, settings_file, user_dir);
            std::scoped_lock lock(g_lock);
            if (!g_again) {
                g_running = false;
                return;
            }
            g_again = false;
        }
    }).detach();
}

} // namespace dcp::device_reports
