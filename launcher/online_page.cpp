#include "online_page.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <utility>

#include "imgui.h"
#include "imgui_internal.h"
#include "integrity_badge.h"
#include "leaderboard_page.h"
#include "character_integrity.h"
#include "localization/ui_text.h"
#include "net/online_version.h"
#include "online_settings.h"
#include "page_margin.h"
#include "settings.h"
#include "trophy_content.h"

namespace dcp {
namespace {

const char* kOnlineHelp =
    "Lets the game's own Online menu create and join rooms. Players meet in the lobby; the game itself runs directly "
    "between your PCs. With Leaderboard Participation on, your Online name and eligible results can appear in the public "
    "Leaderboards.";
const char* kParticipationHelp =
    "On: your Online name, eligible results including combat statistics, and trophy collection appear in the public Leaderboards, and you can see them. "
    "Off: you are removed from every public board and cannot view them; your records are kept for when you turn it on again.";
const char* kNameHelp = "What other players see: up to 16 letters, digits, - or _.";
const char* kFriendCodeHelp = "Share this code so another player can add you.";
const char* kTestHelp = "Checks that you can reach the online service and that other players can reach you. Takes a few "
                        "seconds.";
const char* kPingHelp = "Shows the round trip to the other players in game. F3 switches it while playing.";
const char* kEarlyStoryHelp =
    "Lets you host online play right after the tutorial. The tutorial remains single-player. Only the host needs this "
    "option; guests keep their own campaign progress. Early story rooms are friend/direct only.";
const char* kUnreachable = "Cannot reach the online service right now. Run the Connection test for details.";
const char* kIntegrityShort = "Only clean characters qualify for competitive Leaderboards.";
const char* kIntegritySafe = "Names, colors and appearance changes are safe.";
const char* kIntegrityHelp =
    "Gameplay edits and cheats affect future results for that character. Multiplayer follows the server's rules.";
const char* kIntegrityRefused =
    "This server requires clean characters. Check Character Integrity on the Saves page.";
const char* kIntegrityUnknown =
    "This online service accepts only characters whose integrity is known, and it could not be read for the characters "
    "in play. The Saves page shows each character's integrity.";

const char* UnreachableText(const std::string& refusal) {
    if (refusal == net::kSaveIntegrityMarked) return kIntegrityRefused;
    if (refusal == net::kSaveIntegrityUnknown) return kIntegrityUnknown;
    return kUnreachable;
}
const char* kLobbyHiddenHelp =
    "Enable this option to let other Dragon's Crown Pro players see your Online name and send you a friend request.";
const char* kLobbyShownHelp = "Other Dragon's Crown Pro players can see your Online name and send you a friend request.";
const char* kLobbyEmpty = "No players are currently visible in the Lobby.";
constexpr float kLobbyListMinHeight = 180.0f;

bool OnWindows() { return net::host_platform() == "Windows"; }

ImVec4 Mix(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

// A height of 0 fits the card to its content; any other scrolls inside it.
void BeginCard(const ImVec4& background, const ImVec4& border, float border_width, ImGuiChildFlags flags = 0,
               float height = 0.0f) {
    const float s = ImGui::GetFontSize() / trg::layout::kTextBody;
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, border_width * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * s, 10.0f * s));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, background);
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    ImGui::BeginChild("##card", ImVec2(-FLT_MIN, height),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding |
                          (height > 0.0f ? ImGuiChildFlags_None : ImGuiChildFlags_AutoResizeY) | flags);
}

void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

net::OnlineConfig ConfigOf(const trg::SettingsStore& settings) {
    net::OnlineConfig config = OnlineConfigOf(settings);
    net::apply_environment(config);
    return config;
}

bool AcceptButton(trg::Ui& ui, const char* id) {
    const trg::Theme& t = ui.theme();
    ImGui::PushStyleColor(ImGuiCol_Button, t.accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, t.accent_hot);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, t.accent);
    ImGui::PushStyleColor(ImGuiCol_Text, t.on_accent);
    const float mark = ImGui::GetFontSize() * 0.8f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Button(id);
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    ImGui::RenderCheckMark(ImGui::GetWindowDrawList(), ImVec2(at.x + pad.x, at.y + pad.y + ImGui::GetFontSize() * 0.1f),
                           ImGui::GetColorU32(t.on_accent), mark);
    ImGui::PopStyleColor(4);
    return clicked;
}

// The name, then the status line in the row's help style with "Incompatible" in the attention colour.
void FriendRow(trg::Ui& ui, const OnlinePlayer& player) {
    const FriendStatus status = FriendStatusOf(player);
    ui.RowLeft(player.name.c_str());
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    std::string status_text = status.text;
    const std::string presence = FriendPresence(player);
    if (status_text.rfind(presence, 0) == 0) {
        status_text.replace(0, presence.size(), Tr(presence));
    }
    ImGui::TextColored(ui.theme().dim, "%s", status_text.c_str());
    if (status.incompatible) {
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextColored(ui.theme().dim, " \xC2\xB7 ");
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextColored(ui.theme().warn_dot, "%s", Tr("Incompatible"));
    }
    ImGui::PopFont();
    ui.RowControl();
}

} // namespace

struct OnlinePage::TrophyJob {
    std::mutex mutex;
    bool done = false;
    std::optional<trophy_sync::Collection> result;
};

// The collection goes once per launcher run and account, only when it differs from what the lobby last accepted, with
// one retry: the lobby merges it, so a late or repeated sync changes nothing.
void OnlinePage::SyncTrophies(LauncherSettings& settings, double now) {
    constexpr double kRetrySeconds = 60.0;
    constexpr int kTries = 2;
    const OnlineClient::State& state = client_.state();
    const net::OnlineConfig config = ConfigOf(settings);
    const bool allowed = state.link == OnlineClient::Link::kUp && state.leaderboards >= 3 && state.participation_synced &&
                         config.enabled && LeaderboardsPublishing(settings);
    if (state.link == OnlineClient::Link::kUp && state.leaderboards < 3 && config.enabled && LeaderboardsPublishing(settings)) {
        client_.NeedLeaderboards(3, now);
    }
    if (allowed && (!sync_allowed_ || state.account != sync_account_)) {
        sync_account_ = state.account;
        sync_done_ = false;
        sync_tries_ = 0;
        sync_retry_at_ = 0;
    }
    sync_allowed_ = allowed;
    if (!allowed || sync_done_ || sync_pending_ || now < sync_retry_at_) return;
    if (!collection_read_) {
        if (!trophy_job_) {
            const std::filesystem::path app0 = trophy_game_ ? trophy_game_() : std::filesystem::path();
            if (app0.empty()) {
                sync_done_ = true;
                return;
            }
            trophy_job_ = std::make_shared<TrophyJob>();
            std::thread([job = trophy_job_, app0, user_dir = user_dir_] {
                std::optional<trophy_sync::Collection> collection = trophy_sync::CollectionOf(LoadTrophyPage(app0, user_dir));
                std::lock_guard<std::mutex> lock(job->mutex);
                job->result = std::move(collection);
                job->done = true;
            }).detach();
        }
        std::lock_guard<std::mutex> lock(trophy_job_->mutex);
        if (!trophy_job_->done) return;
        collection_ = std::move(trophy_job_->result);
        collection_read_ = true;
    }
    const std::optional<net::Json> body = collection_ ? trophy_sync::BodyOf(*collection_) : std::nullopt;
    if (!body) {
        sync_done_ = true;
        return;
    }
    const std::string signature = trophy_sync::Signature(*body);
    if (trophy_sync::ReadSent(user_dir_, state.account) == signature) {
        sync_done_ = true;
        return;
    }
    const std::string account = state.account;
    sync_pending_ = client_.Call("leaderboards.collection", *body, [this, account, signature](const net::LobbyMessage& message) {
        sync_pending_ = false;
        if (message.code == "ok") {
            sync_done_ = true;
            trophy_sync::WriteSent(user_dir_, account, signature);
            std::printf("Leaderboards: trophy collection synced, %lld trophies%s\n", (long long)message.body["count"].as_int(),
                        message.body["changed"].as_bool() ? "" : " (unchanged)");
            return;
        }
        std::printf("Leaderboards: trophy collection not synced (%s)\n", message.code.c_str());
        sync_done_ = ++sync_tries_ >= kTries || message.code == "bad_request" || message.code == "not_participating";
        sync_retry_at_ = ImGui::GetTime() + kRetrySeconds;
    });
}

struct OnlinePage::CharacterJob {
    std::mutex mutex;
    bool done = false, changed = false;
    std::string stamp;
    uint64_t epoch = 0;
    character_sync::Snapshot snapshot;
};

void OnlinePage::InvalidateCharacters() {
    ++characters_epoch_;
    characters_check_at_ = 0;
    characters_read_ = false;
    characters_stamp_.clear();
    characters_body_.reset();
    character_integrity_.clear();
    character_integrity_read_ = false;
}

void OnlinePage::SyncCharacters(LauncherSettings& settings, double now) {
    constexpr double kCheckSeconds = 60.0;
    constexpr double kRetrySeconds = 60.0;
    const net::OnlineConfig config = ConfigOf(settings);
    if (!config.enabled) return;
    if (character_job_) {
        std::unique_lock<std::mutex> lock(character_job_->mutex);
        if (!character_job_->done) return;
        if (character_job_->epoch != characters_epoch_) {
            lock.unlock();
            character_job_.reset();
            return;
        }
        if (character_job_->changed) {
            characters_read_ = true;
            characters_stamp_ = character_job_->stamp;
            const character_sync::Snapshot& snapshot = character_job_->snapshot;
            character_integrity_.clear();
            for (const character_sync::Character& c : snapshot.characters) character_integrity_.push_back(c.integrity);
            character_integrity_read_ = snapshot.complete;
            // A PC without characters never replaces what another install shared.
            characters_body_.reset();
            if (!snapshot.characters.empty() && snapshot.complete) characters_body_ = character_sync::BodyOf(snapshot);
            if (!snapshot.complete) characters_read_ = false;
        }
        lock.unlock();
        character_job_.reset();
    } else if (now >= characters_check_at_) {
        characters_check_at_ = now + kCheckSeconds;
        character_job_ = std::make_shared<CharacterJob>();
        std::thread([job = character_job_, user_dir = user_dir_,
                     known = characters_read_ ? std::optional<std::string>(characters_stamp_) : std::nullopt,
                     epoch = characters_epoch_] {
            std::string stamp = character_sync::SavesStamp(user_dir);
            const bool changed = !known || *known != stamp;
            character_sync::Snapshot snapshot;
            if (changed) snapshot = character_sync::ReadSnapshot(user_dir);
            std::lock_guard<std::mutex> lock(job->mutex);
            job->stamp = std::move(stamp);
            job->changed = changed;
            job->epoch = epoch;
            job->snapshot = std::move(snapshot);
            job->done = true;
        }).detach();
    }
    const OnlineClient::State& state = client_.state();
    if (state.link != OnlineClient::Link::kUp || !state.participation_synced || !LeaderboardsPublishing(settings)) return;
    if (state.leaderboards < 6) {
        client_.NeedLeaderboards(6, now);
        return;
    }
    if (!characters_body_ || characters_pending_ || now < characters_retry_at_) return;
    const std::string signature = character_sync::Signature(*characters_body_);
    const std::string account = state.account;
    if (account == characters_account_ && signature == characters_signature_) return;
    if (character_sync::ReadSent(user_dir_, account) == signature) {
        characters_account_ = account;
        characters_signature_ = signature;
        return;
    }
    characters_pending_ = client_.Call("leaderboards.characters", *characters_body_, [this, account, signature](const net::LobbyMessage& message) {
        characters_pending_ = false;
        const bool final = message.code == "ok" || message.code == "bad_request" || message.code == "not_participating";
        if (message.code == "ok") {
            character_sync::WriteSent(user_dir_, account, signature);
            std::printf("Leaderboards: characters synced, %lld character(s)%s\n", (long long)message.body["characters"].as_int(),
                        message.body["changed"].as_bool() ? "" : " (unchanged)");
        } else {
            std::printf("Leaderboards: characters not synced (%s)\n", message.code.c_str());
        }
        if (final) {
            characters_account_ = account;
            characters_signature_ = signature;
        } else {
            characters_retry_at_ = ImGui::GetTime() + kRetrySeconds;
        }
    });
}

OnlinePage::~OnlinePage() {
    if (worker_.joinable()) worker_.join();
}

void OnlinePage::Tick(LauncherSettings& settings, double now) {
    const net::OnlineConfig config = ConfigOf(settings);
    const bool on = config.enabled;
    if (on != was_on_) {
        was_on_ = on;
        ClearTest();
        tab_ = OnlineTab::kSettings;
    }
    ForgetConnectionTestWhenOff(settings, on);
    RecordFinishedTest(settings, on);
    if (std::exchange(confirm_leaderboards_, false) && !ConfirmLeaderboards(settings)) {
        std::printf("Leaderboards: could not save the confirmation\n");
    }
    if (save_title_) client_.SetSaveTitle(save_title_());
    client_.Update(on, config, net::kOnlineGame, now);
    SyncTrophies(settings, now);
    SyncCharacters(settings, now);
}

bool OnlinePage::PlayNeedsTest(const trg::SettingsStore& settings) const {
    const net::OnlineConfig config = ConfigOf(settings);
    return ConnectionTestNeeded(settings, config.enabled, testing_, net::connection_test_port(config));
}

void OnlinePage::RunTest(trg::Ui& ui) {
    if (testing_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    const net::OnlineConfig config = ConfigOf(ui.settings());
    const uint16_t port = net::connection_test_port(config);
    worker_ = std::thread([this, config, port, user_dir = user_dir_, game = std::string(net::kOnlineGame)] {
        net::ConnectionReport report;
        try {
            const net::Identity identity = net::load_identity(user_dir);
            report = net::run_connection_test(config, identity, net::online_name(config.name), game, port);
        } catch (const std::exception& e) {
            std::printf("Connection test: stopped: %s\n", e.what());
            testing_ = false;
            return;
        }
        for (const std::string& detail : report.details) std::printf("Connection test: %s\n", detail.c_str());
        std::printf("Connection test: %s\n", report.verdict.c_str());
        {
            std::lock_guard<std::mutex> lock(mutex_);
            test_ = {true, std::move(report), port};
        }
        testing_ = false;
    });
}

void OnlinePage::RecordFinishedTest(LauncherSettings& settings, bool online_on) {
    uint16_t port = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!test_.done || test_.recorded) return;
        test_.recorded = true;
        port = test_.port;
    }
    if (online_on && !RecordConnectionTest(settings, port)) {
        std::printf("Connection test: could not save that it finished\n");
    }
}

void OnlinePage::ClearTest() {
    std::lock_guard<std::mutex> lock(mutex_);
    test_ = {};
}

void OnlinePage::Draw(trg::Ui& ui) {
    const OnlinePlaySwitch online = ResolveOnlinePlay(ui.settings().GetBool(kOnlineEnabledKey, false));
    const OnlineClient::State& state = client_.state();
    const bool lobby_visible = ui.settings().GetBool(kLobbyVisibleKey, false);
    KeepClearOfScrollbar(std::floor(trg::layout::kContentPadding * ui.scale()));
    for (const OnlineSection section : OnlinePageSections(online.on, tab_, state.incoming.size(), lobby_visible)) {
        switch (section) {
        case OnlineSection::kOnlinePlay: DrawOnlinePlay(ui, online); break;
        case OnlineSection::kTabs: DrawTabs(ui, state.incoming.size()); break;
        case OnlineSection::kFriendRequests: DrawFriendRequests(ui); break;
        case OnlineSection::kOnlineName: ui.InputText("Online name", kNameHelp, kOnlineNameKey, net::kDefaultOnlineName); break;
        case OnlineSection::kFriendCode: DrawFriendCode(ui); break;
        case OnlineSection::kConnectionTest: DrawConnectionTest(ui); break;
        case OnlineSection::kPingDisplay: ui.Toggle("Ping display", kPingHelp, kPingDisplayKey, false, "Off", "On"); break;
        case OnlineSection::kEarlyStoryOnline:
            ui.Toggle("Early Story Online", kEarlyStoryHelp, kEarlyStoryOnlineKey, false, "Off", "On");
            break;
        case OnlineSection::kFriends: DrawFriends(ui); break;
        case OnlineSection::kLobbyVisibility: DrawLobbyVisibility(ui); break;
        case OnlineSection::kLobbyPlayers: DrawLobbyPlayers(ui); break;
        }
    }
    ui.EndRows();
}

void OnlinePage::DrawOnlinePlay(trg::Ui& ui, const OnlinePlaySwitch& online) {
    if (!online.locked) ui.Toggle("Online play", kOnlineHelp, kOnlineEnabledKey, false);
    else ui.Info("Online play", online.on ? "On" : "Off");
    if (online.on) {
        ui.Toggle("Leaderboard Participation", kParticipationHelp, kLeaderboardParticipationKey, true, "Off", "On");
        DrawCharacterIntegrity(ui);
    }
    if (online.on && ui.settings().GetBool(kLeaderboardParticipationKey, true) && !LeaderboardsConfirmed(ui.settings())) {
        ui.EndRows();
        ui.Spacer(4);
        confirm_leaderboards_ = DrawLeaderboardsNotice(ui) || confirm_leaderboards_;
    }
}

// Each character's own integrity, counted; no account or save is classified.
void OnlinePage::DrawCharacterIntegrity(trg::Ui& ui) {
    if (!character_integrity_read_) {
        ui.Info("Character Integrity", Tr("Reading..."));
        return;
    }
    DrawCharacterIntegrityRow(ui, "Character Integrity", kIntegrityShort, character_integrity_);
    DrawSafeNote(ui, kIntegritySafe, kIntegrityHelp);
}

// Plain buttons so keyboard navigation and its highlight work as anywhere else on the page.
void OnlinePage::DrawTabs(trg::Ui& ui, size_t friend_requests) {
    ui.EndRows();
    ui.Spacer(4);
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    const float left = ImGui::GetCursorScreenPos().x;
    const float width = ImGui::GetContentRegionAvail().x;
    float bottom = 0.0f;
    ImVec2 selected_min, selected_max;
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.0f * s, 7.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, t.frame_hot);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, t.frame_active);
    for (const OnlineTab tab : kOnlineTabs) {
        const bool selected = tab == tab_;
        std::string label = Tr(OnlineTabLabel(tab));
        if (tab == OnlineTab::kFriends && friend_requests > 0) label += " (" + std::to_string(friend_requests) + ")";
        if (tab != kOnlineTabs[0]) ImGui::SameLine(0.0f, 0.0f);
        ImGui::PushID(static_cast<int>(tab));
        ImGui::PushStyleColor(ImGuiCol_Text, selected ? t.accent : t.dim);
        if (ImGui::Button(label.c_str())) tab_ = tab;
        ImGui::PopStyleColor();
        ImGui::PopID();
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        bottom = max.y;
        if (selected) {
            selected_min = min;
            selected_max = max;
        }
    }
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(3);
    ImGui::PopFont();
    // Pixel-aligned rectangles, as the row separators are: a long antialiased line is not drawn completely everywhere.
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float base = std::floor(bottom) - 1.0f;
    draw->AddRectFilled(ImVec2(left, base), ImVec2(left + width, base + 1.0f), trg::Col(t.border_row));
    const float thick = std::max(2.0f, std::round(2.0f * s));
    draw->AddRectFilled(ImVec2(selected_min.x, std::floor(bottom) - thick), ImVec2(selected_max.x, std::floor(bottom)),
                        trg::Col(t.accent));
    ui.Spacer(4);
}

void OnlinePage::DrawFriendRequests(trg::Ui& ui) {
    const std::vector<OnlinePlayer> incoming = client_.state().incoming;
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    ui.Spacer(4);
    for (const OnlinePlayer& sender : incoming) {
        ImGui::PushID(("request" + sender.account).c_str());
        BeginCard(ImVec4(t.panel.x, t.panel.y, t.panel.z, 0.96f), ImVec4(t.accent.x, t.accent.y, t.accent.z, 0.55f), 1.0f);
        ImGui::PushFont(ui.fonts().semibold, 0.0f);
        ImGui::TextUnformatted(Tr("New friend request"));
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextUnformatted((sender.name + Tr(" wants to be your friend")).c_str());
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 2.0f * s));
        if (AcceptButton(ui, Tr("     Accept"))) client_.Accept(sender.account);
        ImGui::SameLine();
        if (ImGui::Button(Tr("Decline"))) client_.Decline(sender.account);
        EndCard();
        ImGui::PopID();
        ui.Spacer(4);
    }
}

void OnlinePage::DrawFriendCode(trg::Ui& ui) {
    const OnlineClient::State& state = client_.state();
    ui.RowEmphasized("Your friend code", kFriendCodeHelp);
    ImGui::AlignTextToFramePadding();
    if (state.friend_code.empty()) {
        ImGui::TextDisabled("%s", Tr(state.link == OnlineClient::Link::kUnreachable ? "Not available right now"
                                                                                    : "Connecting..."));
        return;
    }
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    ImGui::TextUnformatted(state.friend_code.c_str());
    ImGui::PopFont();
    ImGui::SameLine();
    if (ImGui::Button(Tr("Copy"), ImVec2(-FLT_MIN, 0))) {
        ImGui::SetClipboardText(state.friend_code.c_str());
        ui.SetStatus("Friend code copied.");
    }
}

bool OnlinePage::DrawRequiredTestRow(trg::Ui& ui, const ConnectionTestLook& look, const char* button, bool focus) {
    ui.RowLeft("Connection test", kTestHelp);
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    ImGui::TextColored(ui.theme().accent, "%s", Tr(look.required_text));
    ImGui::PopFont();
    ui.RowControl();
    ImGui::PushID("Connection test");
    if (focus) ImGui::SetKeyboardFocusHere();
    const bool clicked = look.primary_button ? ui.AccentButton(button) : ImGui::Button(button, ImVec2(-FLT_MIN, 0));
    ImGui::PopID();
    return clicked;
}

void OnlinePage::DrawConnectionTest(trg::Ui& ui) {
    const bool testing = testing_;
    const ConnectionTestLook look = ConnectionTestLookOf(PlayNeedsTest(ui.settings()));
    const char* button = Tr(testing ? "Testing..." : "Run test");
    const bool point = look.panel && pointed_;
    pointed_ = false;
    bool run = false;
    if (look.panel) {
        const trg::Theme& t = ui.theme();
        ui.EndRows();
        if (point) {
            pointed_at_ = ImGui::GetTime();
            ImGui::SetScrollHereY(0.3f);
        }
        const float emphasis = ConnectionTestEmphasis(ImGui::GetTime() - pointed_at_);
        const ImVec4 background = Mix(ImVec4(t.panel.x, t.panel.y, t.panel.z, 0.96f),
                                      ImVec4(t.accent.x, t.accent.y, t.accent.z, 0.96f), 0.06f + 0.12f * emphasis);
        const ImVec4 border = Mix(ImVec4(t.accent.x, t.accent.y, t.accent.z, 0.85f),
                                  ImVec4(t.accent_hot.x, t.accent_hot.y, t.accent_hot.z, 1.0f), emphasis);
        ui.Spacer(4);
        ImGui::PushID("connection-test");
        BeginCard(background, border, 1.5f + 1.5f * emphasis, ImGuiChildFlags_NavFlattened);
        run = DrawRequiredTestRow(ui, look, button, point);
        ui.EndRows();
        if (testing) {
            if (const char* note = ConnectionTestRunningNote(OnWindows())) ui.Help(Tr(note));
        }
        EndCard();
        ImGui::PopID();
        ui.Spacer(4);
    } else {
        run = ui.ButtonRow("Connection test", kTestHelp, button);
    }
    if (run && !testing) RunTest(ui);
    TestResult result;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        result = test_;
    }
    if (!result.done || testing) return;
    ui.EndRows();
    ui.Heading(Tr(result.report.verdict.c_str()));
    for (const auto& line : result.report.lines) {
        using Mark = net::ConnectionReport::Mark;
        const ImVec4 color = line.mark == Mark::kOk ? ui.theme().good_dot : line.mark == Mark::kNote ? ui.theme().dim
                                                                                                     : ui.theme().warn_dot;
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(line.mark == Mark::kOk ? "OK" : line.mark == Mark::kNote ? "--" : "!!");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::TextWrapped("%s: %s", Tr(line.label.c_str()), TrValue(line.text).c_str());
    }
    ui.Spacer();
}

void OnlinePage::DrawFriends(trg::Ui& ui) {
    const OnlineClient::State state = client_.state();
    if (state.link == OnlineClient::Link::kUnreachable) {
        ui.Help(UnreachableText(state.refusal));
    } else if (!state.notice.empty()) {
        ui.Help(TrValue(state.notice).c_str());
    }
    ui.Row("Add a friend", "Their friend code, for example ABCD-EFGH.");
    const char* send = Tr("Send request");
    const float send_width = ImGui::CalcTextSize(send).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - send_width - ImGui::GetStyle().ItemSpacing.x);
    ImGui::InputTextWithHint("##add_code", "XXXX-XXXX", add_code_, sizeof(add_code_), ImGuiInputTextFlags_CharsUppercase);
    ImGui::SameLine();
    if (ImGui::Button(send) && add_code_[0]) {
        client_.AddFriend(add_code_);
        add_code_[0] = 0;
    }
    for (const OnlinePlayer& r : state.outgoing) {
        ui.Row(r.name.c_str(), "Your request is waiting for an answer.");
        ImGui::PushID(("out" + r.account).c_str());
        if (ImGui::Button(Tr("Cancel request"), ImVec2(-FLT_MIN, 0))) client_.Decline(r.account);
        ImGui::PopID();
    }
    for (const OnlinePlayer& f : state.friends) {
        FriendRow(ui, f);
        ImGui::PushID(("f" + f.account).c_str());
        if (ImGui::Button(Tr("Remove"), ImVec2(-FLT_MIN, 0))) client_.Remove(f.account);
        ImGui::PopID();
    }
    if (state.fetched && state.friends.empty() && state.incoming.empty() && state.outgoing.empty()) {
        ui.EndRows();
        ui.Help("No friends yet. A friend in a room appears in the game's Join Friends Room list.");
    }
    ui.EndRows();
}

void OnlinePage::DrawLobbyVisibility(trg::Ui& ui) {
    const bool visible = ui.settings().GetBool(kLobbyVisibleKey, false);
    ui.Toggle("Show me in Lobby", visible ? kLobbyShownHelp : kLobbyHiddenHelp, kLobbyVisibleKey, false, "Off", "On");
    ui.EndRows();
}

void OnlinePage::DrawLobbyPlayer(trg::Ui& ui, const LobbyPlayer& player) {
    const LobbyAction action = LobbyActionOf(player.relation);
    ui.RowLeft(player.name.c_str());
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    std::string client = Tr(LobbyVersionLabel(player));
    if (const std::string platform = LobbyPlatformLabel(player); !platform.empty()) client += " \xC2\xB7 " + Tr(platform);
    ImGui::TextColored(ui.theme().dim, "%s", client.c_str());
    ImGui::PopFont();
    ui.RowControl();
    ImGui::PushID(player.player.c_str());
    if (!action.enabled) {
        ImGui::BeginDisabled();
        ImGui::Button(Tr(action.text), ImVec2(-FLT_MIN, 0));
        ImGui::EndDisabled();
    } else if (action.decline) {
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float half = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
        if (ui.AccentButton(action.text, ImVec2(half, 0))) client_.RequestFromLobby(player.player);
        ImGui::SameLine(0.0f, gap);
        if (ImGui::Button(Tr("Decline"), ImVec2(half, 0))) client_.DeclineFromLobby(player.player);
    } else if (ImGui::Button(Tr(action.text), ImVec2(-FLT_MIN, 0))) {
        client_.RequestFromLobby(player.player);
    }
    ImGui::PopID();
}

void OnlinePage::DrawLobbyHeader(trg::Ui& ui, const OnlineClient::State& state) {
    const std::string title = std::string(Tr("Players in Lobby")) + " (" + std::to_string(state.lobby.size()) + ")";
    ui.Heading(title.c_str());
    const float title_height = ImGui::GetItemRectSize().y;
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const ImGuiStyle& style = ImGui::GetStyle();
    const char* idle = Tr("Refresh lobby");
    const char* busy = Tr("Refreshing...");
    const float button_width = std::max(ImGui::CalcTextSize(idle).x, ImGui::CalcTextSize(busy).x) + style.FramePadding.x * 2.0f;
    float left = right - button_width;
    ImGui::SameLine();
    const float line = ImGui::GetCursorPosY();
    if (state.lobby_fetched) {
        const double now = ImGui::GetTime();
        const int minutes = static_cast<int>((now - state.lobby_updated_at) / 60.0);
        if (minutes != updated_minutes_) {
            updated_minutes_ = minutes;
            updated_text_ = TrValue(LobbyUpdatedText(minutes));
        }
        ImGui::PushFont(nullptr, trg::layout::kTextHelp);
        const ImVec2 text = ImGui::CalcTextSize(updated_text_.c_str());
        left -= text.x + style.ItemSpacing.x;
        ImGui::SameLine(left);
        ImGui::SetCursorPosY(line + (title_height - text.y) * 0.5f);
        ImGui::TextColored(ui.theme().dim, "%s", updated_text_.c_str());
        ImGui::PopFont();
    }
    const bool refreshing = client_.LobbyRefreshing();
    ImGui::SameLine(right - button_width);
    ImGui::SetCursorPosY(line + (title_height - ImGui::GetFrameHeight()) * 0.5f);
    ImGui::BeginDisabled(refreshing || state.link != OnlineClient::Link::kUp);
    if (ImGui::Button((std::string(refreshing ? busy : idle) + "###refresh_lobby").c_str(), ImVec2(button_width, 0))) {
        client_.RefreshLobby(ImGui::GetTime());
    }
    ImGui::EndDisabled();
}

void OnlinePage::DrawLobbyList(trg::Ui& ui, const OnlineClient::State& state) {
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    ui.Spacer(4);
    const float height = std::max(ImGui::GetContentRegionAvail().y - 2.0f * s, kLobbyListMinHeight * s);
    ImGui::PushID("lobby-list");
    BeginCard(ImVec4(t.panel.x, t.panel.y, t.panel.z, 0.96f), t.border_panel, 1.0f, ImGuiChildFlags_NavFlattened, height);
    if (!state.lobby_fetched) {
        if (state.link != OnlineClient::Link::kUnreachable && state.lobby_problem.empty()) ui.Help("Connecting...");
    } else if (state.lobby.empty()) {
        ui.Help(kLobbyEmpty);
    } else {
        for (const LobbyPlayer& player : state.lobby) DrawLobbyPlayer(ui, player);
        ui.EndRows();
        if (state.lobby_total > state.lobby.size()) {
            ui.Help(TrValue(std::to_string(state.lobby_total - state.lobby.size()) + " more players are not shown.").c_str());
        }
    }
    EndCard();
    ImGui::PopID();
}

void OnlinePage::DrawLobbyPlayers(trg::Ui& ui) {
    client_.WatchLobby(ImGui::GetTime());
    const OnlineClient::State state = client_.state();
    DrawLobbyHeader(ui, state);
    if (state.link == OnlineClient::Link::kUnreachable) {
        ui.Help(UnreachableText(state.refusal));
    } else if (!state.lobby_problem.empty()) {
        ui.Help(state.lobby_problem.c_str());
    } else if (!state.notice.empty()) {
        ui.Help(TrValue(state.notice).c_str());
    }
    DrawLobbyList(ui, state);
}

} // namespace dcp
