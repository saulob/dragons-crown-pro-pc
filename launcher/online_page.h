#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "net/connection_test.h"
#include "online_client.h"
#include "character_sync.h"
#include "trophy_sync.h"
#include "online_view.h"
#include "trg/launcher.h"
#include "trg/settings.h"

namespace dcp {

class LauncherSettings;

// The launcher's Online page: the Settings, Friends and Lobby tabs, with online play's switch in Settings. Its lobby link
// (OnlineClient) runs on every launcher frame, not only while the page is shown.
class OnlinePage {
public:
    // `save_title` names the installed game's title id, whose saves the sign-in reports (character_integrity.h).
    explicit OnlinePage(std::filesystem::path user_dir, std::function<std::string()> save_title = {})
        : user_dir_(user_dir), client_(std::move(user_dir)), save_title_(std::move(save_title)) {}
    ~OnlinePage();

    void Tick(LauncherSettings& settings, double now);
    size_t PendingRequests() const { return client_.state().incoming.size(); }
    // Online play is on and no Connection test has finished on the game's UDP port, or one is running.
    bool PlayNeedsTest(const trg::SettingsStore& settings) const;
    // PLAY was pressed while it waits for the test: the next Draw opens its tab, scrolls to the section, brightens it for
    // a moment and focuses Run test.
    void PointToConnectionTest() {
        tab_ = OnlineTab::kSettings;
        pointed_ = true;
    }
    void Draw(trg::Ui& ui);
    // The next Draw starts at the top of the page, with the tabs in view.
    void ShowTab(OnlineTab tab) {
        tab_ = tab;
        scroll_to_top_ = true;
    }
    OnlineClient& client() { return client_; }
    // An Editor Apply changed the save: read the characters again on the next Tick (never on the UI thread).
    void InvalidateCharacters();
    // The installed game's folder, for the trophy collection the Leaderboards share; empty without a game.
    void SetTrophyGame(std::function<std::filesystem::path()> app0) { trophy_game_ = std::move(app0); }

private:
    struct TestResult {
        bool done = false;
        net::ConnectionReport report;
        uint16_t port = 0;
        bool recorded = false;
    };

    struct TrophyJob;
    struct CharacterJob;
    void SyncTrophies(LauncherSettings& settings, double now);
    void SyncCharacters(LauncherSettings& settings, double now);
    void DrawCharacterIntegrity(trg::Ui& ui);
    void RunTest(trg::Ui& ui);
    void ClearTest();
    void RecordFinishedTest(LauncherSettings& settings, bool online_on);
    void DrawOnlinePlay(trg::Ui& ui, const OnlinePlaySwitch& online);
    void DrawOnlineRequired(trg::Ui& ui);
    void DrawParticipation(trg::Ui& ui);
    void DrawTabs(trg::Ui& ui, size_t friend_requests);
    void DrawFriendRequests(trg::Ui& ui);
    void DrawFriendCode(trg::Ui& ui);
    void DrawConnectionTest(trg::Ui& ui);
    bool DrawRequiredTestRow(trg::Ui& ui, const ConnectionTestLook& look, const char* button, bool focus);
    void DrawFriends(trg::Ui& ui);
    void DrawLobbyVisibility(trg::Ui& ui);
    void DrawLobbyPlayers(trg::Ui& ui);
    void DrawLobbyHeader(trg::Ui& ui, const OnlineClient::State& state);
    void DrawLobbyList(trg::Ui& ui, const OnlineClient::State& state);

    std::filesystem::path user_dir_;
    OnlineClient client_;
    std::function<std::string()> save_title_;
    OnlineTab tab_ = OnlineTab::kSettings;
    bool was_on_ = false;
    bool pointed_ = false;
    bool scroll_to_top_ = false;
    bool confirm_leaderboards_ = false;
    double pointed_at_ = -1e9;
    std::mutex mutex_;
    std::thread worker_;
    std::atomic<bool> testing_{false};
    TestResult test_;
    char add_code_[16] = {};
    std::function<std::filesystem::path()> trophy_game_;
    std::shared_ptr<TrophyJob> trophy_job_;
    std::optional<trophy_sync::Collection> collection_;
    bool collection_read_ = false, sync_allowed_ = false, sync_pending_ = false, sync_done_ = false;
    int sync_tries_ = 0;
    double sync_retry_at_ = 0;
    std::string sync_account_;
    // The saves are read again only after they changed (checked every minute while Online play is on); the characters go
    // when the body differs from what the lobby last accepted for the account.
    std::shared_ptr<CharacterJob> character_job_;
    bool characters_read_ = false, characters_pending_ = false;
    double characters_check_at_ = 0, characters_retry_at_ = 0;
    std::string characters_stamp_, characters_account_, characters_signature_;
    uint64_t characters_epoch_ = 0; // changes when an Apply invalidates a read already in flight
    std::optional<net::Json> characters_body_;
    // Each synced character's own integrity, read with the characters.
    std::vector<int> character_integrity_;
    std::vector<IntegrityUnknown> character_unknown_;
    bool character_integrity_read_ = false;
    int updated_minutes_ = -1;
    std::string updated_text_;
    LobbyFilter lobby_filter_ = LobbyFilter::kAll;
};

} // namespace dcp
