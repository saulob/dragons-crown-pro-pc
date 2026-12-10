#include "incident_page.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <thread>
#include <utility>

#include "imgui.h"
#include "imgui_internal.h"
#include "loading_view.h"
#include "localization/ui_text.h"
#include "net/online_version.h"
#include "online_settings.h"
#include "page_margin.h"
#include "trg/platform.h"
#include "utf8.h"

namespace dcp {
namespace {

constexpr float kDescriptionHeight = 112.0f;
constexpr float kPreviewHeight = 300.0f;
constexpr float kAlertTint = 0.16f, kAlertFlashTint = 0.5f;
constexpr float kAlertFlashSeconds = 0.9f;
constexpr char kDot[] = " \xC2\xB7 ";

const char* kCrashDumpHelp =
    "Includes the crash dump to help diagnose the problem. A crash dump may contain process memory used for diagnostics, "
    "and it is not filtered like the log.";
const char* kCrashDumpUnavailable = "The crash dump of this session cannot be sent, so only the log is.";

const char* kPrivacyHeadline = "No personal user data is intentionally included.";
const char* kPrivacyNote =
    "Before anything is sent, the launcher takes addresses, user and "
    "computer names, private folders, passwords, online secrets and other players' details out of the selected log. "
    "Automatic filtering cannot promise to catch everything, so open the preview if you want to check what goes out.";

int KeepDescriptionShort(ImGuiInputTextCallbackData* data) {
    const size_t keep = BytesOfCharacters(std::string_view(data->Buf, size_t(data->BufTextLen)), kMostDescriptionCharacters);
    if (keep < size_t(data->BufTextLen)) data->DeleteChars(int(keep), data->BufTextLen - int(keep));
    return 0;
}

std::string LogDetails(const GameLog& log) {
    return LogDateText(log.written, localization::PortugueseBrazilSelected()) + kDot + LogSizeText(log.bytes);
}

void AccentText(trg::Ui& ui, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().accent);
    ImGui::TextUnformatted(Tr(text));
    ImGui::PopStyleColor();
}

// The session's role, and beside it the crash label when its own dump exists, or how an Android game session ended when it
// failed. Both are small status text under the metadata.
void LogStatusLine(trg::Ui& ui, const GameLog& log) {
    const char* role = LogRoleText(log.role);
    if (!role && !log.Crashed() && !log.failed) return;
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    if (role) AccentText(ui, role);
    if (log.Crashed() || log.failed) {
        if (role) ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
        if (log.Crashed()) {
            ImGui::TextUnformatted(Tr("Crash detected"));
        } else {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::Text("%s: %s", Tr("Ended abnormally"), log.outcome.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::PopStyleColor();
    }
    ImGui::PopFont();
}

ImVec4 AlertedColor(const ImVec4& color, const ImVec4& alert, double seconds) {
    const float flash = std::max(0.0f, 1.0f - float(seconds) / kAlertFlashSeconds);
    const float t = kAlertTint + (kAlertFlashTint - kAlertTint) * flash;
    return ImVec4(color.x + (alert.x - color.x) * t, color.y + (alert.y - color.y) * t, color.z + (alert.z - color.z) * t, color.w);
}

void WarningText(trg::Ui& ui, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
    ImGui::TextWrapped("%s", Tr(text));
    ImGui::PopStyleColor();
}

float SemiboldWidth(trg::Ui& ui, const char* text) {
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    const float width = ImGui::CalcTextSize(Tr(text)).x;
    ImGui::PopFont();
    return width;
}

void FactLabel(trg::Ui& ui, const char* text) {
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    ImGui::TextUnformatted(Tr(text));
    ImGui::PopFont();
}

void FactValue(trg::Ui& ui, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void DrawFactLine(trg::Ui& ui, float left, float right, float y) {
    const float top = std::floor(y);
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(left, top), ImVec2(right, top + 1.0f), ImGui::GetColorU32(ui.theme().border_row));
}

// The launcher's two-pair grid (Ui::InfoGrid) with the button in its empty second-row cell, flush right like the page's other
// buttons. True when it was pressed.
bool DrawLogFacts(trg::Ui& ui, const GameLog& log) {
    const float scale = ui.scale();
    const float padding = trg::layout::kInfoGridPadding * scale;
    const std::string written = LogDateText(log.written, localization::PortugueseBrazilSelected());
    const std::string size = LogSizeText(log.bytes);
    const float left = ImGui::GetCursorScreenPos().x;
    const float room = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, padding));
    if (!ImGui::BeginTable("##selected_log", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoClip)) {
        ImGui::PopStyleVar();
        return false;
    }
    const float weights[4] = {std::max(SemiboldWidth(ui, "Selected log"), SemiboldWidth(ui, "Size")),
                              std::max(ImGui::CalcTextSize(log.name.c_str()).x, ImGui::CalcTextSize(size.c_str()).x),
                              SemiboldWidth(ui, "Last written"), ImGui::CalcTextSize(written.c_str()).x};
    for (const float weight : weights) ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthStretch, std::max(weight, 1.0f));
    ImGui::TableNextColumn();
    FactLabel(ui, "Selected log");
    ImGui::TableNextColumn();
    FactValue(ui, log.name);
    ImGui::TableNextColumn();
    FactLabel(ui, "Last written");
    ImGui::TableNextColumn();
    FactValue(ui, written);

    ImGui::TableNextColumn();
    const float second_row = ImGui::GetCursorScreenPos().y - padding;
    ImGui::AlignTextToFramePadding();
    FactLabel(ui, "Size");
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    FactValue(ui, size);
    ImGui::TableNextColumn();
    const ImVec2 cell = ImGui::GetCursorScreenPos();
    const float width = std::min(trg::layout::ControlColumnWidth(room, scale), left + room - cell.x);
    ImGui::SetCursorScreenPos(ImVec2(left + room - width, cell.y));
    const bool pressed = ImGui::Button(Tr("View selected log"), ImVec2(width, 0));
    ImGui::EndTable();
    ImGui::PopStyleVar();
    DrawFactLine(ui, left, left + room, second_row);
    DrawFactLine(ui, left, left + room, ImGui::GetItemRectMax().y);
    return pressed;
}

} // namespace

IncidentPage::IncidentPage(Places places) : places_(std::move(places)), my_reports_(places_.user_dir / kReportHistoryFile) {}

void IncidentPage::Draw(trg::Ui& ui, const ReportFacts& facts) {
    CollectDelivery();
    CollectDumpRetry();
    if (activation_.Entered(ImGui::GetFrameCount())) {
        net::OnlineConfig config = OnlineConfigOf(ui.settings());
        net::apply_environment(config);
        my_reports_.Refresh(config);
        // Logs change while the page is away: a game run ends, and on Android its outcome is added a moment later.
        if (!scan_ && !previewed_ && !delivery_ && !dump_retry_) logs_found_ = false;
    }
    CollectLogScan();
    if (Loading()) {
        StartLogScan();
        DrawLoadingView(ui, "Loading Bug Report...");
        return;
    }
    const bool sending = delivery_ != nullptr || dump_retry_ != nullptr;
    if (CheckDraft(description_, !logs_.empty()) != problem_) problem_ = DraftProblem::kNone;
    KeepClearOfScrollbar(std::floor(trg::layout::kContentPadding * ui.scale()));
    AccentText(ui, kPrivacyHeadline);
    ui.Paragraph(kPrivacyNote);
    if (my_reports_.HasUpdates()) {
        const bool reply = my_reports_.HasNewReply();
        if (ui.ButtonRow(reply ? "A report has a new reply" : "A report has an update",
                         reply ? "The developer replied to one of your reports." : "Its status changed since you last looked.", "Show")) {
            my_reports_.ShowUpdate();
        }
    }
    form_top_ = ImGui::GetCursorPosY();
    ui.Heading("1. Report the problem");
    DrawDescription(ui, sending);
    ui.Heading("2. Choose one game log");
    DrawLogs(ui, sending);
    ui.Heading("3. Preview what will be sent");
    DrawPreview(ui, facts, sending);
    ui.Heading("4. Send");
    DrawSend(ui, facts, sending);
    ui.EndRows();
    my_reports_.Draw(ui, facts);
    ui.EndRows();
    if (my_reports_.TakeNewReportRequest()) ImGui::SetScrollY(form_top_);
}

void IncidentPage::StartLogScan() {
    if (scan_) return;
    scan_ = std::make_shared<LogScan>();
    std::thread([scan = scan_, folder = places_.logs_dir, running_log = places_.running_log] {
        scan->logs = FindGameLogs(folder, running_log);
        scan->done = true;
    }).detach();
}

void IncidentPage::CollectLogScan() {
    if (!scan_ || !scan_->done) return;
    logs_ = std::move(scan_->logs);
    scan_.reset();
    logs_found_ = true;
    SelectLog(DefaultGameLog(logs_));
}

void IncidentPage::FindLogs() {
    logs_ = FindGameLogs(places_.logs_dir, places_.running_log);
    logs_found_ = true;
    SelectLog(DefaultGameLog(logs_));
}

// Choosing a log chooses its crash report too: attached unless the player says otherwise, and only when it can be sent.
void IncidentPage::SelectLog(size_t index) {
    selected_ = index;
    attach_crash_report_ = !logs_.empty() && DefaultAttachCrashReport(logs_[selected_]);
}

void IncidentPage::CollectDelivery() {
    if (!delivery_ || !delivery_->done) return;
    result_ = delivery_->receipt;
    if (result_->outcome == IncidentOutcome::kSent) sent_report_remembered_ = my_reports_.Remember(*delivery_->package, *result_);
    delivery_.reset();
    bring_result_into_view_ = true;
    if (result_->outcome == IncidentOutcome::kSent) {
        description_[0] = '\0';
        ForgetPreview();
    }
}

void IncidentPage::ForgetPreview() {
    previewed_.reset();
    preview_text_.clear();
    log_failed_ = false;
}

bool IncidentPage::AcceptDraft() {
    problem_ = CheckDraft(description_, !logs_.empty());
    problem_time_ = ImGui::GetTime();
    bring_problem_into_view_ = problem_ != DraftProblem::kNone;
    return problem_ == DraftProblem::kNone;
}

std::shared_ptr<const IncidentPackage> IncidentPage::BuildPackage(const ReportFacts& facts) {
    log_failed_ = false;
    const PrivateFacts private_facts = GatherPrivateFacts(places_.install_folders, places_.user_dir);
    std::optional<IncidentPackage> package =
        BuildIncidentPackage(description_, logs_[selected_], facts, private_facts, attach_crash_report_ && logs_[selected_].CanAttachCrash());
    if (!package) {
        log_failed_ = true;
        bring_problem_into_view_ = true;
        FindLogs();
        return nullptr;
    }
    return std::make_shared<const IncidentPackage>(std::move(*package));
}

void IncidentPage::TogglePreview(const ReportFacts& facts) {
    if (previewed_) {
        ForgetPreview();
        return;
    }
    if (!AcceptDraft()) return;
    previewed_ = BuildPackage(facts);
    if (previewed_) preview_text_ = IncidentPreviewText(*previewed_);
}

void IncidentPage::Send(trg::Ui& ui, const ReportFacts& facts) {
    if (!AcceptDraft()) return;
    std::shared_ptr<const IncidentPackage> package = previewed_ ? previewed_ : BuildPackage(facts);
    if (!package) return;
    net::OnlineConfig config = OnlineConfigOf(ui.settings());
    net::apply_environment(config);
    result_.reset();
    delivery_ = std::make_shared<Delivery>();
    delivery_->package = package;
    sent_dump_ = package->crash_dump;
    bring_result_into_view_ = true;
    std::thread([delivery = delivery_, package = std::move(package), config = std::move(config), user_dir = places_.user_dir] {
        delivery->receipt = FileIncident(config, user_dir, net::kOnlineGame, *package);
        delivery->done = true;
    }).detach();
}

void IncidentPage::CollectDumpRetry() {
    if (!dump_retry_ || !dump_retry_->done) return;
    if (result_) result_->crash = dump_retry_->outcome;
    dump_retry_.reset();
    bring_result_into_view_ = true;
}

void IncidentPage::RetryDump(trg::Ui& ui) {
    if (!result_ || !sent_dump_ || result_->ticket.empty() || result_->credential.empty() || dump_retry_) return;
    net::OnlineConfig config = OnlineConfigOf(ui.settings());
    net::apply_environment(config);
    dump_retry_ = std::make_shared<DumpRetry>();
    bring_result_into_view_ = true;
    std::thread([retry = dump_retry_, config = std::move(config), ticket = result_->ticket, receipt = result_->credential,
                 dump = *sent_dump_] {
        retry->outcome = UploadCrashDump(config, ticket, receipt, dump);
        retry->done = true;
    }).detach();
}

void IncidentPage::DrawDescription(trg::Ui& ui, bool sending) {
    const bool too_short = problem_ == DraftProblem::kDescriptionTooShort;
    if (too_short && std::exchange(bring_problem_into_view_, false)) ImGui::SetKeyboardFocusHere();
    const ImVec4 frame = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    ImGui::BeginDisabled(sending);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, too_short ? AlertedColor(frame, ui.theme().warn_dot, ImGui::GetTime() - problem_time_) : frame);
    const ImGuiInputTextFlags flags = ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_CallbackEdit;
    if (ImGui::InputTextMultiline("##description", description_, sizeof(description_),
                                  ImVec2(-FLT_MIN, kDescriptionHeight * ui.scale()), flags, KeepDescriptionShort)) {
        ForgetPreview();
    }
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    const size_t used = CountCharacters(description_);
    const std::string counter = std::to_string(used) + " / " + std::to_string(kMostDescriptionCharacters);
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    ImGui::TextColored(used >= kMostDescriptionCharacters ? ui.theme().warn_dot : ui.theme().dim, "%s", counter.c_str());
    if (too_short) {
        ImGui::SameLine();
        ImGui::TextColored(ui.theme().warn_dot, "%s", Tr("Please describe the problem, minimum 10 characters"));
    }
    ImGui::PopFont();
    ui.Help("What were you doing, what went wrong, and does it happen every time?");
}

void IncidentPage::DrawLogs(trg::Ui& ui, bool sending) {
    if (logs_.empty()) {
        ui.Paragraph("No game log is available yet, so a report cannot be sent. Start the game once and try again. With "
                     "Detailed logging off on the About page, only sessions that crashed keep a log.");
        if (problem_ == DraftProblem::kNoLog) {
            if (std::exchange(bring_problem_into_view_, false)) ImGui::SetScrollHereY();
            WarningText(ui, "There is no game log to send.");
        }
        return;
    }
    ui.Help("The newest logs of the game, most recent first. Only the one you choose is sent.");
    for (size_t i = 0; i < logs_.size(); ++i) {
        const std::string details = LogDetails(logs_[i]);
        ui.RowLeft(logs_[i].name.c_str(), details.c_str());
        LogStatusLine(ui, logs_[i]);
        ui.RowControl();
        ImGui::PushID(int(i));
        ImGui::BeginDisabled(sending);
        ImGui::AlignTextToFramePadding();
        if (ImGui::RadioButton(Tr("Send this log"), selected_ == i) && selected_ != i) {
            SelectLog(i);
            ForgetPreview();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ui.EndRows();
    if (log_failed_) {
        if (std::exchange(bring_problem_into_view_, false)) ImGui::SetScrollHereY();
        WarningText(ui, "That log could not be read. Choose another one and try again.");
    }
    const GameLog& log = logs_[selected_];
    if (DrawLogFacts(ui, log)) trg::OpenUrl(Utf8(log.path));
    DrawCrashReport(ui, sending);
}

void IncidentPage::DrawCrashReport(trg::Ui& ui, bool sending) {
    const GameLog& log = logs_[selected_];
    if (!log.Crashed()) return;
    const bool attachable = log.CanAttachCrash();
    ImGui::BeginDisabled(sending || !attachable);
    if (ImGui::Checkbox(Tr("Attach crash report"), &attach_crash_report_)) ForgetPreview();
    ImGui::EndDisabled();
    ui.Help(attachable ? kCrashDumpHelp : kCrashDumpUnavailable);
}

void IncidentPage::DrawPreview(trg::Ui& ui, const ReportFacts& facts, bool sending) {
    ImGui::BeginDisabled(sending);
    const bool clicked = ui.ButtonRow("Preview", "Shows exactly what will be sent, after the privacy filter.",
                                      PreviewButtonText(previewed_ != nullptr));
    ImGui::EndDisabled();
    if (clicked) TogglePreview(facts);
    ui.EndRows();
    if (previewed_) {
        // ReadOnly: ImGui never writes to the text it is given.
        ImGui::InputTextMultiline("##preview", preview_text_.data(), preview_text_.size() + 1,
                                  ImVec2(-FLT_MIN, kPreviewHeight * ui.scale()),
                                  ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap);
    }
}

void IncidentPage::DrawSend(trg::Ui& ui, const ReportFacts& facts, bool sending) {
    ImGui::BeginDisabled(sending);
    const bool clicked = ui.ButtonRow("Send report", "Sends the selected log after the privacy filter is applied.",
                                      sending ? "Sending..." : "Send report", true);
    ImGui::EndDisabled();
    if (clicked) Send(ui, facts);
    ui.EndRows();
    DrawResult(ui);
    if (std::exchange(bring_result_into_view_, false)) ImGui::SetScrollHereY(1.0f);
}

void IncidentPage::DrawResult(trg::Ui& ui) {
    if (delivery_) {
        ui.Spacer(4);
        ui.StatusCard(trg::Status::kBusy, "Sending your report...", "This takes a few seconds.");
        return;
    }
    if (dump_retry_) {
        ui.Spacer(4);
        ui.StatusCard(trg::Status::kBusy, "Uploading the crash report...", "This can take a little longer than the report itself.");
        return;
    }
    if (!result_) return;
    ui.Spacer(4);
    switch (result_->outcome) {
    case IncidentOutcome::kSent: {
        const std::string id = std::string(Tr("Report ID:")) + " " + result_->ticket;
        ui.StatusCard(trg::Status::kReady, "Report sent successfully", id.c_str());
        ui.Spacer(4);
        if (ImGui::Button(Tr("Copy report ID"))) {
            ImGui::SetClipboardText(result_->ticket.c_str());
            ui.SetStatus("Report ID copied.");
        }
        if (!sent_report_remembered_) ui.Help("The report was sent, but it could not be added to My reports on this PC.");
        if (result_->crash == CrashUpload::kUploaded) ui.Help("The crash report was uploaded with it.");
        if (result_->crash == CrashUpload::kFailed) {
            WarningText(ui, "The report was sent, but its crash report could not be uploaded.");
            if (sent_dump_ && !result_->credential.empty() && ImGui::Button(Tr("Retry crash report upload"))) RetryDump(ui);
        }
        break;
    }
    case IncidentOutcome::kRecentLimit:
    case IncidentOutcome::kDailyLimit:
        ui.StatusCard(trg::Status::kAttention, IncidentLimitTitle(result_->outcome), "Please try again later");
        break;
    case IncidentOutcome::kUnreachable:
        ui.StatusCard(trg::Status::kAttention, "Cannot reach the online service",
                      "Check your connection and press Send report again; your text is kept.");
        break;
    case IncidentOutcome::kRefused:
        ui.StatusCard(trg::Status::kAttention, "The report was not accepted",
                      "Change the description or choose another log, then send it again.");
        break;
    case IncidentOutcome::kServiceError:
        ui.StatusCard(trg::Status::kAttention, "The online service could not take the report",
                      "This is not your fault. Try again in a few minutes; your text is kept.");
        break;
    }
}

} // namespace dcp
