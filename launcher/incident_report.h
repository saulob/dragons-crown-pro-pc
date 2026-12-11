// The Bug Report page's work without a window: the logs it offers, the report it builds and the sending of it.
//
// A report is built into an IncidentPackage, whether or not the player previews it. The preview and the request both read
// that package's fields, so what the player can read is what goes out.
#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "log_scrubber.h"
#include "net/json.h"
#include "net/online_config.h"
#include "report_history.h"

namespace dcp {

// Android keeps a launcher log and one log per game run, so it lists more to reach as many runs.
#ifdef __ANDROID__
inline constexpr size_t kMostGameLogs = 10;
#else
inline constexpr size_t kMostGameLogs = 5;
#endif
inline constexpr size_t kFewestDescriptionCharacters = 10;
inline constexpr size_t kMostDescriptionCharacters = 500;
// Twice the largest log of 79 real sessions (33 KB). A log with 64 KiB of line breaks still fits the lobby's frame once
// JSON has escaped them (server/lobby/src/incidents.js).
inline constexpr size_t kMostLogBytes = 64 * 1024;
// A real crash dump holds thread stacks and module lists without the heap, far below this. server/lobby/src/incidents.js
// refuses more.
inline constexpr size_t kMostDumpBytes = 8 * 1024 * 1024;
inline constexpr size_t kFewestDumpBytes = 32;
inline constexpr size_t kDumpChunkBytes = 64 * 1024;
// The runtime writes the dump, then the last lines of its log: the two files end within this of each other. A dump of another
// session that reused the log's number is older than that.
inline constexpr int kDumpPairingSeconds = 120;
inline constexpr int kDumpUploadAttempts = 3;

// The facts block a clipped Android log keeps from its start (session, device, GPU and runtime lines).
inline constexpr size_t kMostSessionFactsBytes = 8 * 1024;

// How far a session got: kGameStarted left the launcher for the game, kGameplay reached the game's own code.
enum class LogActivity { kLauncher, kGameStarted, kGameplay };

// kNone is a session that started the game without reaching its own code.
enum class LogRole { kNone, kCurrentLauncher, kCurrentGameplay, kLastGameplay, kOtherGameplay, kOtherLauncher };

// kNone: the dump can be sent. The others say why not: kMissing and kNotThisLog mean no dump belongs to the log at all.
enum class DumpProblem { kNone, kMissing, kNotThisLog, kNotAFile, kEmpty, kTooLarge, kNotADump };

struct CrashDump {
    std::filesystem::path path;
    std::string name;
    uintmax_t bytes = 0;
};

struct GameLog {
    std::filesystem::path path;
    std::string name;
    std::time_t written = 0;
    uintmax_t bytes = 0;
    LogActivity activity = LogActivity::kLauncher;
    LogRole role = LogRole::kNone;
    // The session ended in a crash: its own dump exists beside it. `crash_problem` is whether that dump can be sent.
    std::optional<CrashDump> crash;
    DumpProblem crash_problem = DumpProblem::kMissing;
    // From an Android game session's "[outcome]" lines (android SessionOutcome.java); desktop logs have none.
    bool failed = false;
    std::string outcome;

    bool Crashed() const { return crash.has_value(); }
    bool CanAttachCrash() const { return crash.has_value() && crash_problem == DumpProblem::kNone; }
};

// The logs in `folder`: `running_log` (this launcher's own session) first, then newest first. Left out: other files and
// sessions that closed in the launcher without starting the game.
std::vector<GameLog> FindGameLogs(const std::filesystem::path& folder, const std::filesystem::path& running_log,
                                  size_t most = kMostGameLogs);

// "dragons_crown_pro_NNN.log" (desktop) or "dcp_android_NNN.log" (Android).
bool IsGameLogName(std::string_view name);

// "dragons_crown_pro_003.dmp" for "dragons_crown_pro_003.log"; empty for any other name, Android logs included.
std::string DumpNameOf(std::string_view log_name);

// Whether `dump` may go with `log`: the log's own name with .dmp, beside it, a regular file written in the log's session, of a
// size and kind a minidump has. A dump of another run, a path with folders in it and a link are never sent.
DumpProblem CheckCrashDump(const GameLog& log, const std::filesystem::path& dump);

// The default of the "Attach crash report" box for a selected log.
bool DefaultAttachCrashReport(const GameLog& log);

// The log a report is most likely about: the newest Android game session that failed, else the newest that started the
// game, not this launcher's own session.
size_t DefaultGameLog(const std::vector<GameLog>& logs);

// English, for Tr; nullptr for kNone.
const char* LogRoleText(LogRole role);
const char* PreviewButtonText(bool preview_open);

// "Nov 5, 2026 03:51", or "05/11/2026 03:51" in Portuguese; local time.
std::string LogDateText(std::time_t written, bool portuguese);
// "184 KB", "1.2 MB".
std::string LogSizeText(uintmax_t bytes);

// The bytes of `text` that hold its first `most` UTF-8 characters.
size_t BytesOfCharacters(std::string_view text, size_t most);
size_t CountCharacters(std::string_view text);

enum class DraftProblem { kNone, kDescriptionTooShort, kNoLog };
// Spaces around the description do not count toward its length.
DraftProblem CheckDraft(std::string_view description, bool has_log);

// The fields of the installed game and this PC that go with every report.
struct ReportFacts {
    std::string launcher_version;
    std::string game_build;
    std::string game_version;
    std::string cusa;
    std::string operating_system;
};

// "Windows 11 (build 26200)", "Steam Deck: SteamOS 3.6", "Android 14 (API 34)".
std::string OperatingSystemText();

struct IncidentField {
    std::string_view key;   // the request's member
    std::string_view label; // English; the preview translates it
    std::string value;
};

struct IncidentPackage {
    std::vector<IncidentField> fields;
    // Announced in the request and sent as a file after it, when the player asked for it and it still passed the check.
    std::optional<CrashDump> crash_dump;
    bool crash_dump_requested = false;
    const std::string& Value(std::string_view key) const;
};

// The end of `text`, at most `most` bytes, starting on a whole line.
std::string LastBytes(std::string_view text, size_t most);

// A session's own facts from the start of its log, at most kMostSessionFactsBytes: on Android the "[session]",
// "[device]" and native GPU, memory and runtime lines; on desktop the build, CPU, renderer, GPU, driver and profile lines.
std::string SessionFacts(std::string_view head);

// The "[outcome] failed:" and "result:" lines of an Android game session's end.
struct SessionEnd {
    bool recorded = false;
    bool failed = false;
    std::string result;
};
SessionEnd ReadSessionEnd(std::string_view tail);

// Scrubs the log's text and bounds it. nullopt when the log cannot be read or holds nothing. With `attach_crash_dump` the log's
// own dump goes along when it can; the dump is read from the file again when it is sent, never kept in memory.
std::optional<IncidentPackage> BuildIncidentPackage(std::string_view description, const GameLog& log, const ReportFacts& facts,
                                                    const PrivateFacts& private_facts, bool attach_crash_dump = false);

std::string IncidentPreviewText(const IncidentPackage& package);
net::Json IncidentRequestBody(const IncidentPackage& package);

enum class IncidentOutcome { kSent, kRecentLimit, kDailyLimit, kUnreachable, kRefused, kServiceError };

// What a lobby answer means for the page.
IncidentOutcome IncidentOutcomeOf(const std::string& code);

// English, for Tr; nullptr unless `outcome` is one of the two limits.
const char* IncidentLimitTitle(IncidentOutcome outcome);

// kFailed: the report was filed, its crash dump did not arrive; the player can try again with the same Report ID.
enum class CrashUpload { kNotRequested, kUploaded, kFailed };

struct IncidentReceipt {
    IncidentOutcome outcome = IncidentOutcome::kServiceError;
    std::string ticket;
    // Proves ownership of this one report. Empty from a service without receipts. Never logged.
    std::string credential;
    int64_t submitted_at = 0;
    CrashUpload crash = CrashUpload::kNotRequested;
};

// What My reports keeps of a sent report.
TrackedReport TrackedReportOf(const IncidentPackage& package, const IncidentReceipt& receipt);

// The newest reports in `reports`, as the lookup operation takes them.
net::Json IncidentStatusRequest(const std::vector<TrackedReport>& reports);
std::vector<ReportStatus> ReadReportStatuses(const net::Json& answer);
// The stored report as the same fields a preview shows.
IncidentPackage SentReportOf(const net::Json& report);

inline constexpr char kIncidentOperation[] = "incident.file";
inline constexpr char kIncidentStatusOperation[] = "incident.status";
inline constexpr char kIncidentReadOperation[] = "incident.read";
inline constexpr char kIncidentFeedbackOperation[] = "incident.feedback";
inline constexpr char kIncidentDumpOperation[] = "incident.dump";
inline constexpr char kIncidentDumpEndOperation[] = "incident.dump_end";

// kStale: the open request changed or the service no longer has the report, so the answer was not taken; check again.
enum class FeedbackOutcome { kSaved, kStale, kUnreachable, kFailed };

FeedbackOutcome FeedbackOutcomeOf(const std::string& code);

// What happened to one answer, for the log. `stage` is "connect" or "call"; `code` is the lobby's or the transport's; `detail`
// is what the lobby named, or the connect error.
struct FeedbackAnswer {
    FeedbackOutcome outcome = FeedbackOutcome::kFailed;
    std::string stage;
    std::string code;
    std::string detail;
};

// `reply` is the lobby's answer to the request, null when none arrived. An accepted answer must confirm `requested`.
FeedbackAnswer FeedbackAnswerOf(const std::string& code, const net::Json& reply, std::string_view requested);

net::Json IncidentFeedbackRequest(const TrackedReport& report, std::string_view result, const ReportFacts& facts);

// Signs in without showing the player online, sends the package and closes. Blocks: run it off the UI thread. Online Play
// does not have to be on, and the online identity is made if this PC has none.
IncidentReceipt FileIncident(const net::OnlineConfig& config, const std::filesystem::path& user_dir, const std::string& game,
                             const IncidentPackage& package);

// Sends the dump of an already filed report, in chunks read from the file, resuming from what the service already holds. Blocks.
// Uses the receipt as proof, so it needs no account and never files a second report.
CrashUpload UploadCrashDump(const net::OnlineConfig& config, const std::string& ticket, const std::string& receipt,
                            const CrashDump& dump);

// Both block, take no account and need no Online Play: the receipts are the only proof sent. nullopt when the service could
// not answer, or for FetchSentReport when it no longer has the report. An answer to FetchReportStatuses leaves out each report
// whose receipt the service does not know, which is how a report deleted there shows.
std::optional<std::vector<ReportStatus>> FetchReportStatuses(const net::OnlineConfig& config, const std::vector<TrackedReport>& reports);
std::optional<IncidentPackage> FetchSentReport(const net::OnlineConfig& config, const TrackedReport& report);
// Blocks, takes no account: run it off the UI thread.
FeedbackAnswer SendTestFeedback(const net::OnlineConfig& config, const TrackedReport& report, std::string_view result,
                                const ReportFacts& facts);

} // namespace dcp
