#include "incident_report.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>

#include "localization/ui_text.h"
#include "net/identity.h"
#include "net/lobby_link.h"
#include "net/online_version.h"
#include "utf8.h"

#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace dcp {
namespace fs = std::filesystem;
namespace {

constexpr std::string_view kLogPrefix = "dragons_crown_pro_";
// android/app/src/main/java/io/github/dragonscrownpropc/DiagnosticLog.java and SessionOutcome.java write these.
constexpr std::string_view kAndroidLogPrefix = "dcp_android_";
constexpr std::string_view kAndroidLauncherSession = "[session] launcher session ";
constexpr std::string_view kAndroidGameSession = "[session] game session ";
constexpr std::string_view kAndroidLauncherEnd = "] END launcher (";
constexpr std::string_view kOutcomeFailed = " [outcome] failed: ";
constexpr std::string_view kOutcomeResult = " [outcome] result: ";
constexpr std::string_view kSessionFactMarks[] = {
    "[session] ", "[device] ", "] native library: ", "] guest CPU backend", "] Vulkan driver: ", "] build ", "GPU: ",
    "Swapchain: ", "VideoOut", "game boot memory", "BufferCache: ", "patches", "Renderer: ", "audio: ", "Audio: ",
    "game surface", "Character integrity: store ", "Leaderboards: character integrity: ", "Combat Statistics: character ",
};
// Desktop logs: whole-line prefixes (src/loader.c, dcp_build_id, vk_instance.cpp, the presenter), so that the GPU's own
// messages never match. The extension list is left out: it is long and names no hardware.
constexpr std::string_view kDesktopFactPrefixes[] = {
    "Build: version=", "Build: git_commit=", "CPU: ", "Host: ", "DCP: game build ", "Renderer: ", "Display: ",
    "GPU: selected ", "GPU: Vulkan device ", "GPU: Vulkan compatibility: profile=", "GPU: vertex input ", "Issue84 diag: active ",
    "Issue84 summary f=300 ", "Pipeline creation: failure ", "Swapchain: images requested ",
    "Character integrity: store ", "Leaderboards: character integrity: ", "Combat Statistics: character ",
};
constexpr std::string_view kDesktopFactExclusion = "GPU: Vulkan device extensions: ";
constexpr size_t kSessionEndBytes = 16 * 1024;
constexpr std::string_view kLogSuffix = ".log";
constexpr std::string_view kDumpSuffix = ".dmp";
constexpr char kMinidumpSignature[] = {'M', 'D', 'M', 'P'};
// "DI", version 1, crash dump bytes: server/lobby/src/incidents.js DUMP_FRAME.
constexpr uint8_t kDumpFrameHeader[] = {0x44, 0x49, 1, 1};
constexpr int kDumpRetryPauseMs = 250;
constexpr size_t kFewestLogDigits = 3, kMostLogDigits = 10;
constexpr size_t kLogsLookedAt = 200;
constexpr size_t kSessionHeadBytes = 128 * 1024;
// More than the report keeps, so that scrubbing cannot leave it short.
constexpr size_t kLogTailBytes = 256 * 1024;

// src/loader.c, launcher/launcher.cpp and src/runtime_thread.c write these.
constexpr std::string_view kGameStartMarks[] = {"Launcher: closed, starting the game", "DCP: game build"};
constexpr std::string_view kLauncherClosedMark = "Launcher: closed";
constexpr std::string_view kGuestCodeMark = "Runtime: guest thread '";

constexpr char kDescriptionKey[] = "description";
constexpr char kLogTextKey[] = "log_text";
constexpr size_t kReceiptHexDigits = 64;

struct FieldName {
    std::string_view key;
    std::string_view label;
};
constexpr FieldName kFieldNames[] = {
    {kDescriptionKey, "Description"},
    {"launcher_version", "Launcher version"},
    {"game_build", "Game build"},
    {"game_version", "Game version"},
    {"cusa", "CUSA"},
    {"operating_system", "Operating system"},
    {"log_file", "Selected log"},
    {"log_clipped", "Log shortened to its end"},
    {kLogTextKey, "Log after privacy filtering"},
};

IncidentReceipt NotSent(IncidentOutcome outcome) {
    IncidentReceipt receipt;
    receipt.outcome = outcome;
    return receipt;
}

bool IsReceipt(std::string_view text) {
    return text.size() == kReceiptHexDigits &&
           std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

bool IsNumberedLog(std::string_view name, std::string_view prefix) {
    if (!name.starts_with(prefix) || !name.ends_with(kLogSuffix)) return false;
    name.remove_prefix(prefix.size());
    name.remove_suffix(kLogSuffix.size());
    return name.size() >= kFewestLogDigits && name.size() <= kMostLogDigits &&
           std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool IsDesktopLogName(std::string_view name) { return IsNumberedLog(name, kLogPrefix); }

bool StartsLikeMinidump(const fs::path& file) {
    char head[sizeof(kMinidumpSignature)] = {};
    std::ifstream in(file, std::ios::binary);
    in.read(head, sizeof(head));
    return size_t(in.gcount()) == sizeof(head) && std::equal(std::begin(head), std::end(head), std::begin(kMinidumpSignature));
}

std::string ReadPart(const fs::path& file, uintmax_t offset, size_t size) {
    std::ifstream in(file, std::ios::binary);
    std::string text(size, '\0');
    in.seekg(std::streamoff(offset));
    in.read(text.data(), std::streamsize(size));
    text.resize(size_t(std::max<std::streamsize>(in.gcount(), 0)));
    return text;
}

struct Session {
    LogActivity activity = LogActivity::kLauncher;
    bool closed_in_launcher = false;
};

Session ReadSession(const fs::path& file) {
    const std::string head = ReadPart(file, 0, kSessionHeadBytes);
    const auto holds = [&](std::string_view mark) { return head.find(mark) != std::string::npos; };
    // An Android launcher log never holds the game; it counts as closed once its launcher returned.
    if (holds(kAndroidLauncherSession)) return {LogActivity::kLauncher, holds(kAndroidLauncherEnd)};
    if (holds(kGuestCodeMark)) return {LogActivity::kGameplay, false};
    if (holds(kAndroidGameSession)) return {LogActivity::kGameStarted, false};
    if (std::any_of(std::begin(kGameStartMarks), std::end(kGameStartMarks), holds)) return {LogActivity::kGameStarted, false};
    return {LogActivity::kLauncher, holds(kLauncherClosedMark)};
}

std::string_view LineAfter(std::string_view text, size_t at) {
    const size_t end = text.find('\n', at);
    std::string_view line = text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
    return line;
}

std::time_t SystemTimeOf(fs::file_time_type written) {
    const auto system = std::chrono::system_clock::now() +
                        std::chrono::duration_cast<std::chrono::system_clock::duration>(written - fs::file_time_type::clock::now());
    return std::chrono::system_clock::to_time_t(system);
}

struct Candidate {
    fs::path path;
    std::string name;
    fs::file_time_type written;
    uintmax_t bytes = 0;
    bool running = false;
};

bool IsRunningLog(const fs::path& file, const fs::path& running_log) {
    std::error_code ec;
    return !running_log.empty() && (file == running_log || fs::equivalent(file, running_log, ec));
}

// A directory listing lags behind a file that is still open, so the running log is asked for its own size and time.
std::vector<Candidate> LogCandidates(const fs::path& folder, const fs::path& running_log) {
    std::vector<Candidate> found;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entry;
        const std::string name = Utf8(it->path().filename());
        if (!IsGameLogName(name) || !it->is_regular_file(entry) || it->is_symlink(entry)) continue;
        const bool running = IsRunningLog(it->path(), running_log);
        const uintmax_t bytes = running ? fs::file_size(it->path(), entry) : it->file_size(entry);
        const fs::file_time_type written = running ? fs::last_write_time(it->path(), entry) : it->last_write_time(entry);
        if (entry || (bytes == 0 && !running)) continue;
        found.push_back({it->path(), name, written, bytes, running});
    }
    std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) {
        if (a.running != b.running) return a.running;
        return a.written != b.written ? a.written > b.written : a.name > b.name;
    });
    return found;
}

void MarkLastGameplay(std::vector<GameLog>& logs) {
    const auto played = [](const GameLog& log) { return log.activity == LogActivity::kGameplay; };
    const auto last = std::find_if(logs.begin(), logs.end(), played);
    if (last != logs.end() && last->role == LogRole::kNone) last->role = LogRole::kLastGameplay;
    for (GameLog& log : logs) {
        if (log.role != LogRole::kNone) continue;
        if (log.activity == LogActivity::kGameplay) log.role = LogRole::kOtherGameplay;
        else if (log.activity == LogActivity::kLauncher) log.role = LogRole::kOtherLauncher;
    }
}

// A dump that exists and belongs to the log is a crash; whether it can be sent is a separate question.
void NoteCrash(GameLog& log) {
    const std::string name = DumpNameOf(log.name);
    if (name.empty()) return;
    const fs::path path = log.path.parent_path() / name;
    const DumpProblem problem = CheckCrashDump(log, path);
    if (problem != DumpProblem::kNone && problem != DumpProblem::kTooLarge && problem != DumpProblem::kNotADump) return;
    std::error_code ec;
    log.crash = CrashDump{path, name, fs::file_size(path, ec)};
    log.crash_problem = problem;
}

std::string TrimmedDescription(std::string_view text) {
    constexpr std::string_view kSpace = " \t\r\n";
    const size_t first = text.find_first_not_of(kSpace);
    if (first == std::string_view::npos) return {};
    return std::string(text.substr(first, text.find_last_not_of(kSpace) - first + 1));
}

#ifdef _WIN32
std::string WindowsVersionText() {
    // GetVersionEx answers with the version the manifest declares, not the running one.
    using GetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto get_version = ntdll ? reinterpret_cast<GetVersion>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion"))) : nullptr;
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (!get_version || get_version(&version) != 0) return "Windows";
    constexpr DWORD kFirstWindows11Build = 22000;
    const char* name = version.dwMajorVersion == 10 ? (version.dwBuildNumber >= kFirstWindows11Build ? "Windows 11" : "Windows 10")
                                                    : "Windows";
    return std::string(name) + " (build " + std::to_string(version.dwBuildNumber) + ")";
}
#elif !defined(__ANDROID__)
std::string LinuxDistributionText() {
    std::ifstream in("/etc/os-release");
    constexpr std::string_view kKey = "PRETTY_NAME=";
    for (std::string line; std::getline(in, line);) {
        if (!line.starts_with(kKey)) continue;
        std::string value = line.substr(kKey.size());
        std::erase(value, '"');
        return value;
    }
    return {};
}
#endif

} // namespace

std::vector<GameLog> FindGameLogs(const fs::path& folder, const fs::path& running_log, size_t most) {
    std::vector<GameLog> logs;
    std::vector<Candidate> candidates = LogCandidates(folder, running_log);
    if (candidates.size() > kLogsLookedAt) candidates.resize(kLogsLookedAt);
    for (const Candidate& candidate : candidates) {
        if (logs.size() == most) break;
        const Session session = ReadSession(candidate.path);
        // A session that ended without closing the launcher stays: that is what a launcher crash leaves.
        if (session.closed_in_launcher && !candidate.running) continue;
        LogRole role = LogRole::kNone;
        if (candidate.running) {
            role = session.activity == LogActivity::kGameplay ? LogRole::kCurrentGameplay : LogRole::kCurrentLauncher;
        }
        GameLog log{candidate.path, candidate.name, SystemTimeOf(candidate.written), candidate.bytes, session.activity, role, std::nullopt,
                    DumpProblem::kMissing, false, {}};
        NoteCrash(log);
        if (!IsDesktopLogName(candidate.name)) {
            const uintmax_t from = candidate.bytes > kSessionEndBytes ? candidate.bytes - kSessionEndBytes : 0;
            SessionEnd end = ReadSessionEnd(ReadPart(candidate.path, from, size_t(candidate.bytes - from)));
            log.failed = end.failed;
            log.outcome = std::move(end.result);
        }
        logs.push_back(std::move(log));
    }
    MarkLastGameplay(logs);
    return logs;
}

bool IsGameLogName(std::string_view name) { return IsDesktopLogName(name) || IsNumberedLog(name, kAndroidLogPrefix); }

std::string DumpNameOf(std::string_view log_name) {
    if (!IsDesktopLogName(log_name)) return {};
    return std::string(log_name.substr(0, log_name.size() - kLogSuffix.size())) + std::string(kDumpSuffix);
}

DumpProblem CheckCrashDump(const GameLog& log, const fs::path& dump) {
    const std::string expected = DumpNameOf(log.name);
    if (expected.empty() || Utf8(dump.filename()) != expected) return DumpProblem::kNotThisLog;
    if (dump.lexically_normal().parent_path() != log.path.lexically_normal().parent_path()) return DumpProblem::kNotThisLog;
    std::error_code ec;
    const fs::file_status status = fs::symlink_status(dump, ec);
    if (ec || !fs::exists(status)) return DumpProblem::kMissing;
    if (!fs::is_regular_file(status)) return DumpProblem::kNotAFile;
    const fs::file_time_type written = fs::last_write_time(dump, ec);
    if (ec) return DumpProblem::kMissing;
    if (std::abs(std::difftime(SystemTimeOf(written), log.written)) > kDumpPairingSeconds) return DumpProblem::kNotThisLog;
    const uintmax_t size = fs::file_size(dump, ec);
    if (ec || size == 0) return DumpProblem::kEmpty;
    if (size > kMostDumpBytes) return DumpProblem::kTooLarge;
    if (size < kFewestDumpBytes || !StartsLikeMinidump(dump)) return DumpProblem::kNotADump;
    return DumpProblem::kNone;
}

bool DefaultAttachCrashReport(const GameLog& log) { return log.CanAttachCrash(); }

size_t DefaultGameLog(const std::vector<GameLog>& logs) {
    const auto failed = std::find_if(logs.begin(), logs.end(), [](const GameLog& log) { return log.failed; });
    if (failed != logs.end()) return size_t(failed - logs.begin());
    const auto started = std::find_if(logs.begin(), logs.end(), [](const GameLog& log) { return log.activity != LogActivity::kLauncher; });
    if (started != logs.end()) return size_t(started - logs.begin());
    const auto earlier = std::find_if(logs.begin(), logs.end(), [](const GameLog& log) {
        return log.role != LogRole::kCurrentLauncher && log.role != LogRole::kCurrentGameplay;
    });
    return earlier == logs.end() ? 0 : size_t(earlier - logs.begin());
}

const char* LogRoleText(LogRole role) {
    switch (role) {
    case LogRole::kCurrentLauncher: return "Current launcher session";
    case LogRole::kCurrentGameplay: return "Current session \xC2\xB7 Launcher + gameplay";
    case LogRole::kLastGameplay: return "Last gameplay";
    case LogRole::kOtherGameplay: return "Gameplay session";
    case LogRole::kOtherLauncher: return "Launcher only";
    case LogRole::kNone: break;
    }
    return nullptr;
}

const char* PreviewButtonText(bool preview_open) { return preview_open ? "Close preview" : "Open preview"; }

std::string LogDateText(std::time_t written, bool portuguese) {
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &written);
#else
    localtime_r(&written, &local);
#endif
    char text[40];
    if (portuguese) {
        std::snprintf(text, sizeof(text), "%02d/%02d/%04d %02d:%02d", local.tm_mday, local.tm_mon + 1, local.tm_year + 1900,
                      local.tm_hour, local.tm_min);
    } else {
        std::snprintf(text, sizeof(text), "%s %d, %04d %02d:%02d", kMonths[std::clamp(local.tm_mon, 0, 11)], local.tm_mday,
                      local.tm_year + 1900, local.tm_hour, local.tm_min);
    }
    return text;
}

std::string LogSizeText(uintmax_t bytes) {
    constexpr uintmax_t kKilobyte = 1024, kMegabyte = kKilobyte * 1024;
    char text[32];
    if (bytes < kMegabyte) {
        std::snprintf(text, sizeof(text), "%llu KB", static_cast<unsigned long long>(std::max<uintmax_t>(1, (bytes + kKilobyte / 2) / kKilobyte)));
    } else {
        std::snprintf(text, sizeof(text), "%.1f MB", double(bytes) / double(kMegabyte));
    }
    return text;
}

size_t BytesOfCharacters(std::string_view text, size_t most) {
    size_t characters = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;
        if (characters == most) return i;
        ++characters;
    }
    return text.size();
}

size_t CountCharacters(std::string_view text) {
    return size_t(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

DraftProblem CheckDraft(std::string_view description, bool has_log) {
    if (CountCharacters(TrimmedDescription(description)) < kFewestDescriptionCharacters) return DraftProblem::kDescriptionTooShort;
    return has_log ? DraftProblem::kNone : DraftProblem::kNoLog;
}

std::string OperatingSystemText() {
#ifdef _WIN32
    return WindowsVersionText();
#elif defined(__ANDROID__)
    char release[PROP_VALUE_MAX] = {}, api[PROP_VALUE_MAX] = {};
    __system_property_get("ro.build.version.release", release);
    __system_property_get("ro.build.version.sdk", api);
    std::string text = net::host_platform();
    if (release[0]) text += std::string(" ") + release;
    if (api[0]) text += std::string(" (API ") + api + ")";
    return text;
#else
    const std::string distribution = LinuxDistributionText();
    return distribution.empty() ? net::host_platform() : net::host_platform() + ": " + distribution;
#endif
}

const std::string& IncidentPackage::Value(std::string_view key) const {
    static const std::string missing;
    const auto found = std::find_if(fields.begin(), fields.end(), [&](const IncidentField& field) { return field.key == key; });
    return found == fields.end() ? missing : found->value;
}

std::string LastBytes(std::string_view text, size_t most) {
    if (text.size() <= most) return std::string(text);
    std::string_view tail = text.substr(text.size() - most);
    const size_t line = tail.find('\n');
    if (line != std::string_view::npos && line + 1 < tail.size()) tail.remove_prefix(line + 1);
    return std::string(tail);
}

std::string SessionFacts(std::string_view head) {
    const bool android =
        head.find(kAndroidLauncherSession) != std::string_view::npos || head.find(kAndroidGameSession) != std::string_view::npos;
    const auto is_fact = [&](std::string_view line) {
        if (android) {
            return std::any_of(std::begin(kSessionFactMarks), std::end(kSessionFactMarks),
                               [&](std::string_view mark) { return line.find(mark) != std::string_view::npos; });
        }
        return !line.starts_with(kDesktopFactExclusion) &&
               std::any_of(std::begin(kDesktopFactPrefixes), std::end(kDesktopFactPrefixes),
                           [&](std::string_view prefix) { return line.starts_with(prefix); });
    };
    std::string facts;
    for (size_t at = 0; at < head.size();) {
        const size_t end = head.find('\n', at);
        if (end == std::string_view::npos) break; // a cut last line
        const std::string_view line = head.substr(at, end - at + 1);
        at = end + 1;
        if (!is_fact(line)) continue;
        if (facts.size() + line.size() > kMostSessionFactsBytes) break;
        facts += line;
    }
    return facts;
}

SessionEnd ReadSessionEnd(std::string_view tail) {
    SessionEnd end;
    const size_t failed = tail.rfind(kOutcomeFailed);
    if (failed == std::string_view::npos) return end;
    end.recorded = true;
    end.failed = LineAfter(tail, failed + kOutcomeFailed.size()) == "yes";
    const size_t result = tail.find(kOutcomeResult, failed);
    if (result != std::string_view::npos) end.result = std::string(LineAfter(tail, result + kOutcomeResult.size()));
    return end;
}

std::optional<IncidentPackage> BuildIncidentPackage(std::string_view description, const GameLog& log, const ReportFacts& facts,
                                                    const PrivateFacts& private_facts, bool attach_crash_dump) {
    std::error_code ec;
    const uintmax_t size = fs::file_size(log.path, ec);
    if (ec || size == 0) return std::nullopt;
    const uintmax_t offset = size > kLogTailBytes ? size - kLogTailBytes : 0;
    std::string raw = ReadPart(log.path, offset, size_t(size - offset));
    if (raw.empty()) return std::nullopt;
    if (offset > 0) {
        const size_t line = raw.find('\n');
        if (line != std::string::npos) raw.erase(0, line + 1);
    }
    const std::string scrubbed = ScrubText(raw, private_facts);
    std::string text = LastBytes(scrubbed, kMostLogBytes);
    if (text.find_first_not_of(" \t\n") == std::string::npos) return std::nullopt;
    const bool clipped = offset > 0 || text.size() < scrubbed.size();
    if (clipped) {
        // The device and GPU lines open a session; a long one would lose them to its end.
        const std::string session_facts = ScrubText(SessionFacts(ReadPart(log.path, 0, kSessionHeadBytes)), private_facts);
        if (!session_facts.empty()) {
            const std::string header = "== session facts from the start of the log ==\n";
            const std::string footer = "== end of the log ==\n";
            const size_t room = kMostLogBytes - std::min(kMostLogBytes, session_facts.size() + header.size() + footer.size());
            text = header + session_facts + footer + LastBytes(text, room);
        }
    }

    std::string summary = ScrubText(TrimmedDescription(description), private_facts);
    summary.resize(BytesOfCharacters(summary, kMostDescriptionCharacters));
    if (summary.empty()) return std::nullopt;

    std::string values[] = {std::move(summary), facts.launcher_version, facts.game_build, facts.game_version, facts.cusa,
                            facts.operating_system, log.name, clipped ? "yes" : "no", std::move(text)};
    IncidentPackage package;
    for (size_t i = 0; i < std::size(kFieldNames); ++i) package.fields.push_back({kFieldNames[i].key, kFieldNames[i].label, std::move(values[i])});
    package.crash_dump_requested = attach_crash_dump;
    if (attach_crash_dump && log.crash && CheckCrashDump(log, log.crash->path) == DumpProblem::kNone) {
        std::error_code size_error;
        package.crash_dump = CrashDump{log.crash->path, log.crash->name, fs::file_size(log.crash->path, size_error)};
    }
    return package;
}

IncidentPackage SentReportOf(const net::Json& report) {
    IncidentPackage package;
    for (const FieldName& name : kFieldNames) package.fields.push_back({name.key, name.label, report[name.key].as_string()});
    return package;
}

std::string IncidentPreviewText(const IncidentPackage& package) {
    std::string out;
    for (const IncidentField& field : package.fields) {
        const std::string label = Tr(std::string(field.label));
        if (field.key == kDescriptionKey || field.key == kLogTextKey) {
            out += (out.empty() ? "" : "\n") + label + ":\n" + field.value + "\n";
            if (field.key == kDescriptionKey) out += "\n";
        } else {
            out += label + ": " + (field.value.empty() ? "-" : field.value) + "\n";
        }
    }
    if (package.crash_dump) {
        out += "\n" + std::string(Tr("Crash report")) + ": " + package.crash_dump->name + " (" + LogSizeText(package.crash_dump->bytes) +
               ", " + Tr("sent as a file, not shown here") + ")\n";
    }
    return out;
}

net::Json IncidentRequestBody(const IncidentPackage& package) {
    net::Json body = net::Json::Object();
    for (const IncidentField& field : package.fields) body.set(field.key, field.value);
    if (package.crash_dump) {
        body.set("dump_file", package.crash_dump->name);
        body.set("dump_bytes", int64_t(package.crash_dump->bytes));
    }
    return body;
}

IncidentOutcome IncidentOutcomeOf(const std::string& code) {
    if (code == "ok") return IncidentOutcome::kSent;
    if (code == "incident_hourly_limit" || code == "limit") return IncidentOutcome::kRecentLimit;
    if (code == "incident_daily_limit") return IncidentOutcome::kDailyLimit;
    if (code == "bad_request" || code == "too_large") return IncidentOutcome::kRefused;
    if (code == net::kLinkLost || code == net::kUnreachable || code == "timeout") return IncidentOutcome::kUnreachable;
    return IncidentOutcome::kServiceError;
}

const char* IncidentLimitTitle(IncidentOutcome outcome) {
    if (outcome == IncidentOutcome::kRecentLimit) return "Too many reports were sent recently";
    if (outcome == IncidentOutcome::kDailyLimit) return "Daily report limit reached";
    return nullptr;
}

TrackedReport TrackedReportOf(const IncidentPackage& package, const IncidentReceipt& receipt) {
    TrackedReport report;
    report.ticket = receipt.ticket;
    report.receipt = receipt.credential;
    report.submitted_at = receipt.submitted_at;
    report.status_updated_at = receipt.submitted_at;
    report.description = package.Value(kDescriptionKey);
    report.log_file = package.Value("log_file");
    report.launcher_version = package.Value("launcher_version");
    report.game_build = package.Value("game_build");
    report.cusa = package.Value("cusa");
    report.operating_system = package.Value("operating_system");
    return report;
}

net::Json IncidentStatusRequest(const std::vector<TrackedReport>& reports) {
    net::Json list = net::Json::Array();
    for (size_t i = 0; i < std::min(reports.size(), kMostTrackedReports); ++i) {
        net::Json claim = net::Json::Object();
        claim.set("ticket", reports[i].ticket);
        claim.set("receipt", reports[i].receipt);
        list.push(std::move(claim));
    }
    net::Json body = net::Json::Object();
    body.set("reports", std::move(list));
    return body;
}

std::vector<ReportStatus> ReadReportStatuses(const net::Json& answer) {
    std::vector<ReportStatus> statuses;
    if (!answer["reports"].is_array()) return statuses;
    for (const net::Json& entry : answer["reports"].items()) {
        const std::string& feedback = entry["test_feedback"].as_string();
        statuses.push_back({entry["ticket"].as_string(), entry["status"].as_string(), entry["status_updated_at"].as_int(),
                            entry["fixed_version"].as_string(), entry["player_message"].as_string(),
                            feedback == kTestFixed || feedback == kTestNotFixed ? feedback : std::string()});
    }
    return statuses;
}

FeedbackOutcome FeedbackOutcomeOf(const std::string& code) {
    if (code == "ok") return FeedbackOutcome::kSaved;
    if (code == "stale_request" || code == "already_answered" || code == "not_found") return FeedbackOutcome::kStale;
    if (code == net::kLinkLost || code == net::kUnreachable || code == "timeout") return FeedbackOutcome::kUnreachable;
    return FeedbackOutcome::kFailed;
}

FeedbackAnswer FeedbackAnswerOf(const std::string& code, const net::Json& reply, std::string_view requested) {
    constexpr size_t kMostDetailBytes = 80;
    FeedbackAnswer answer;
    answer.stage = "call";
    answer.code = code;
    answer.detail = reply["detail"].as_string().substr(0, kMostDetailBytes);
    answer.outcome = FeedbackOutcomeOf(code);
    if (answer.outcome == FeedbackOutcome::kSaved && reply["test_feedback"].as_string() != requested) {
        answer.outcome = FeedbackOutcome::kFailed;
        answer.code = "malformed_reply";
        answer.detail = "test_feedback";
    }
    return answer;
}

net::Json IncidentFeedbackRequest(const TrackedReport& report, std::string_view result, const ReportFacts& facts) {
    net::Json body = net::Json::Object();
    body.set("ticket", report.ticket);
    body.set("receipt", report.receipt);
    body.set("revision", report.status_updated_at);
    body.set("result", std::string(result));
    body.set("launcher_version", facts.launcher_version);
    body.set("game_build", facts.game_build);
    return body;
}

namespace {

enum class DumpStep { kDone, kRetry, kStop };

net::Json ReceiptClaim(const std::string& ticket, const std::string& receipt) {
    net::Json claim = net::Json::Object();
    claim.set("ticket", ticket);
    claim.set("receipt", receipt);
    return claim;
}

// One pass on an open connection: ask where the service's copy ends, send the rest in chunks read from the file, close the
// upload. kRetry for a connection that failed, kStop for anything another try cannot mend.
DumpStep SendDumpOnce(net::LobbySession& session, const net::Json& claim, const CrashDump& dump) {
    std::error_code ec;
    if (fs::file_size(dump.path, ec) != dump.bytes || ec) return DumpStep::kStop;
    std::string code;
    const std::optional<net::Json> begun = session.call(kIncidentDumpOperation, claim, &code);
    if (!begun) return code == "not_found" || code == "bad_request" || code == "too_large" ? DumpStep::kStop : DumpStep::kRetry;
    if ((*begun)["bytes"].as_u64() != dump.bytes) return DumpStep::kStop;
    if ((*begun)["complete"].as_bool()) return DumpStep::kDone;
    uint64_t at = (*begun)["stored"].as_u64();
    if (at > dump.bytes) return DumpStep::kStop;
    std::ifstream in(dump.path, std::ios::binary);
    if (!in) return DumpStep::kStop;
    in.seekg(std::streamoff(at));
    constexpr size_t kHeader = sizeof(kDumpFrameHeader);
    std::vector<uint8_t> frame(kHeader + kDumpChunkBytes);
    std::copy(std::begin(kDumpFrameHeader), std::end(kDumpFrameHeader), frame.begin());
    while (at < dump.bytes) {
        const size_t want = size_t(std::min<uint64_t>(kDumpChunkBytes, dump.bytes - at));
        in.read(reinterpret_cast<char*>(frame.data() + kHeader), std::streamsize(want));
        if (size_t(in.gcount()) != want) return DumpStep::kStop;
        if (!session.send_binary(frame.data(), kHeader + want)) return DumpStep::kRetry;
        at += want;
    }
    if (session.call(kIncidentDumpEndOperation, claim, &code)) return DumpStep::kDone;
    return code == "bad_request" || code == "not_found" ? DumpStep::kStop : DumpStep::kRetry;
}

// `open` is the connection that filed the report, when there is one; later tries open their own, which need no sign-in.
CrashUpload UploadCrashDumpOn(const net::OnlineConfig& config, net::LobbySession* open, const std::string& ticket,
                              const std::string& receipt, const CrashDump& dump) {
    const net::Json claim = ReceiptClaim(ticket, receipt);
    net::LobbySession own;
    net::LobbySession* session = open;
    for (int attempt = 0; attempt < kDumpUploadAttempts; ++attempt) {
        if (!session || !session->connected()) {
            if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(kDumpRetryPauseMs * attempt));
            std::string error;
            if (config.lobby.empty() || !own.connect(config.lobby, &error)) continue;
            session = &own;
        }
        const DumpStep step = SendDumpOnce(*session, claim, dump);
        if (step == DumpStep::kDone) {
            std::printf("Bug report: crash report %s uploaded for %s\n", dump.name.c_str(), ticket.c_str());
            return CrashUpload::kUploaded;
        }
        session->close();
        if (step == DumpStep::kStop) break;
    }
    std::printf("Bug report: crash report %s was not uploaded for %s\n", dump.name.c_str(), ticket.c_str());
    return CrashUpload::kFailed;
}

} // namespace

CrashUpload UploadCrashDump(const net::OnlineConfig& config, const std::string& ticket, const std::string& receipt,
                            const CrashDump& dump) {
    return UploadCrashDumpOn(config, nullptr, ticket, receipt, dump);
}

IncidentReceipt FileIncident(const net::OnlineConfig& config, const fs::path& user_dir, const std::string& game,
                             const IncidentPackage& package) {
    const net::Identity identity = net::load_identity(user_dir);
    if (!identity.ok()) {
        std::printf("Bug report: no online identity (%s)\n", identity.error.c_str());
        return {};
    }
    net::LobbySession session;
    std::string error, refusal;
    if (!session.open(config.lobby, net::hello_body(identity, net::online_name(config.name), game, false), nullptr, &error, 8000,
                      &refusal)) {
        std::printf("Bug report: no session: %s\n", error.c_str());
        return NotSent(refusal.empty() ? IncidentOutcome::kUnreachable : IncidentOutcomeOf(refusal));
    }
    std::string code;
    const std::optional<net::Json> answer = session.call(kIncidentOperation, IncidentRequestBody(package), &code);
    if (!answer) {
        session.close();
        std::printf("Bug report: not accepted (%s)\n", code.c_str());
        return NotSent(IncidentOutcomeOf(code));
    }
    const std::string ticket = (*answer)["ticket"].as_string();
    if (ticket.empty()) {
        session.close();
        return {};
    }
    std::printf("Bug report: sent as %s\n", ticket.c_str());
    const std::string& credential = (*answer)["receipt"].as_string();
    IncidentReceipt receipt{IncidentOutcome::kSent, ticket, IsReceipt(credential) ? credential : std::string(), (*answer)["submitted_at"].as_int()};
    if (package.crash_dump) {
        receipt.crash = receipt.credential.empty() || (*answer)["dump"].as_string() != "expected"
                            ? CrashUpload::kFailed
                            : UploadCrashDumpOn(config, &session, ticket, receipt.credential, *package.crash_dump);
    } else if (package.crash_dump_requested) {
        receipt.crash = CrashUpload::kFailed;
    }
    session.close();
    return receipt;
}

std::optional<std::vector<ReportStatus>> FetchReportStatuses(const net::OnlineConfig& config, const std::vector<TrackedReport>& reports) {
    net::LobbySession session;
    std::string error, code;
    if (!session.connect(config.lobby, &error)) return std::nullopt;
    const std::optional<net::Json> answer = session.call(kIncidentStatusOperation, IncidentStatusRequest(reports), &code);
    session.close();
    if (!answer || !(*answer)["reports"].is_array()) return std::nullopt;
    return ReadReportStatuses(*answer);
}

std::optional<IncidentPackage> FetchSentReport(const net::OnlineConfig& config, const TrackedReport& report) {
    net::LobbySession session;
    std::string error, code;
    if (!session.connect(config.lobby, &error)) return std::nullopt;
    net::Json body = net::Json::Object();
    body.set("ticket", report.ticket);
    body.set("receipt", report.receipt);
    const std::optional<net::Json> answer = session.call(kIncidentReadOperation, std::move(body), &code);
    session.close();
    if (!answer) return std::nullopt;
    return SentReportOf((*answer)["report"]);
}

FeedbackAnswer SendTestFeedback(const net::OnlineConfig& config, const TrackedReport& report, std::string_view result,
                                const ReportFacts& facts) {
    net::LobbySession session;
    std::string error, code;
    if (!session.connect(config.lobby, &error)) return {FeedbackOutcome::kUnreachable, "connect", net::kUnreachable, error};
    session.call(kIncidentFeedbackOperation, IncidentFeedbackRequest(report, result, facts), &code);
    const FeedbackAnswer answer = FeedbackAnswerOf(code, session.last_reply(), result);
    session.close();
    return answer;
}

} // namespace dcp
