// The launcher's Leaderboards page: public Players, Characters, Trophies and Boss Battle rankings, community statistics
// and the player's own records. Rankings are read over the Online page's lobby link, one request at a time, only while the
// page is shown and Online play is on; local records are read on a worker thread.
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

#include <map>

#include "home_community.h"
#include "leaderboard_model.h"
#include "page_icons.h"

namespace trg {
class Ui;
}

namespace dcp {

class OnlineClient;

// The installed game's trophy list as this PC holds it: names and icons are shown from here, never from the lobby.
struct LocalTrophy {
    int id = 0;
    int grade = 0; // 1 Platinum .. 4 Bronze, 0 unknown
    bool hidden = false, unlocked = false;
    std::string name;
    std::filesystem::path icon;
};
struct LocalTrophies {
    std::string np_comm_id; // "" without a readable trophy pack
    int unlocked = 0, total = 0, percent = 0;
    int earned[4] = {}, totals[4] = {}; // platinum, gold, silver, bronze
    std::vector<LocalTrophy> trophies;  // empty when the list is unreadable (no Trophy Key)
};

// Everything the page reads from this PC; built on a worker thread.
struct LocalSnapshot {
    leaderboards::LocalRecords records;
    std::optional<LocalTrophies> trophies;
    std::vector<leaderboards::CombatCharacter> combat;
};

struct LeaderboardHooks {
    std::function<OnlineClient*()> client;
    std::function<void()> confirm_notice;
    std::function<void()> open_online_page;
    std::function<void()> open_trophies_page;
    // Called on the UI thread; the loader it returns runs on a worker thread: files only, no launcher state.
    std::function<std::function<LocalSnapshot()>()> local_loader;
    std::function<ImTextureID(const FileIconAsset& icon, int pixels)> icon_texture;
    std::function<ImTextureID(const std::filesystem::path& png)> trophy_icon;
    std::function<ImTextureID(int class_index, int pixels)> class_face;
    std::function<void()> enable_participation;
    // Home's MOST PLAYED CLASSES panel at the cursor; without it Community draws plain bars.
    std::function<void(trg::Ui& ui, const char* title, float width, const std::vector<home::RankedClass>& ranked)> class_panel;
};

inline constexpr FileIconAsset kLeaderboardIcon{"leaderboards.svg", 0.86f};
inline constexpr FileIconAsset kTrophyCupIcon{"trophies.svg", 0.86f};

// The yellow card of the Leaderboards' and Online notices: a title, an optional line and one accent button; true when
// pressed.
bool AttentionCard(trg::Ui& ui, const char* id, const char* title, const char* text, const char* button);

// The Leaderboards notice card (Online and Leaderboards pages); true when Confirm was pressed.
bool DrawLeaderboardsNotice(trg::Ui& ui);

class LeaderboardPage {
public:
    LeaderboardPage(std::filesystem::path user_dir, LeaderboardHooks hooks);
    ~LeaderboardPage();
    void Draw(trg::Ui& ui);
    // The selected tab survives leaving the page, as on the Online page.
    leaderboards::Tab tab() const { return tab_; }
    void ShowTab(leaderboards::Tab tab) { tab_ = tab; }
    // An Editor Apply changed the local save: the next Draw reads it again (on a worker thread).
    void InvalidateLocal();
    // The level this character ranks with, from the last My Records answer; 0 when it is not known.

private:
    enum class Access { kOnlineOff, kConnecting, kUnreachable, kUnsupported, kReady };
    struct Search {
        char text[40] = {};
        std::string applied;
        double edited_at = -1;
    };
    struct Background;
    struct Wanted {
        std::string key;
        const char* op;
        net::Json body;
    };

    Access AccessNow(bool online_on) const;
    int ServerVersion() const;
    void Want(const std::string& key, const char* op, net::Json body);
    void SendWanted(double now);
    void LoadLocal();
    void PollLocal();

    void DrawTop(trg::Ui& ui, Access access);
    void DrawBanner(trg::Ui& ui, Access access, bool online_on, bool participating);
    void DrawTabs(trg::Ui& ui, Access access, double now);
    bool DrawTabGate(trg::Ui& ui, Access access);
    bool DrawAnswerState(trg::Ui& ui, const std::string& key, const leaderboards::AnswerCache::Entry* entry, double now);
    void DrawLoading(trg::Ui& ui, const char* text);

    void DrawPlayers(trg::Ui& ui, double now);
    void DrawCharacters(trg::Ui& ui, double now);
    void DrawCombat(trg::Ui& ui, double now);
    void DrawBossBattle(trg::Ui& ui, double now);
    bool DrawVersionGate(trg::Ui& ui, int needed, const char* what);
    void DrawClassShares(trg::Ui& ui, const char* title, const std::vector<leaderboards::NamedCount>& counts);
    void DrawMyCharacters(trg::Ui& ui, const leaderboards::MyRecords& mine);
    void DrawMyCombat(trg::Ui& ui, const leaderboards::MyRecords* mine);
    void DrawBoard(trg::Ui& ui, const leaderboards::Board* boards, size_t count, leaderboards::Board& board,
                   leaderboards::Filters& filters, int& page, Search& search, std::optional<leaderboards::RankPage>& shown,
                   double now);
    void DrawTable(trg::Ui& ui, leaderboards::Board board, const leaderboards::Filters& filters,
                   const leaderboards::RankPage& page, bool stale, int scroll_row);
    void DrawPager(trg::Ui& ui, leaderboards::Board board, const leaderboards::RankPage& page, int& current);
    bool DrawShowMe(trg::Ui& ui, float line_top, double now);
    void DrawSearchStatus(trg::Ui& ui, const std::optional<leaderboards::RankPage>& shown, int& page, Search& search);
    void DrawTrophies(trg::Ui& ui, double now);
    void DrawTrophyList(trg::Ui& ui, const char* title, const std::vector<leaderboards::TrophyStat>& list, size_t count,
                        const char* empty);
    void DrawCommunity(trg::Ui& ui, double now);
    void DrawMyRecords(trg::Ui& ui, double now);
    void DrawProfile(trg::Ui& ui, const leaderboards::MyRecords& mine);
    void DrawLocal(trg::Ui& ui, const leaderboards::MyRecords* mine);
    void DrawTrophyCollection(trg::Ui& ui);

    void DrawCards(trg::Ui& ui, const std::vector<std::pair<std::string, std::string>>& cards, int columns);
    void DrawBars(trg::Ui& ui, const char* title, const std::vector<std::pair<std::string, int64_t>>& rows, bool faces);
    void DrawGradeCup(ImVec2 at, float size, int grade);
    void DrawMedal(ImVec2 at, float size, leaderboards::Medal medal);
    bool DrawClassFace(const std::string& klass, float size);
    const LocalTrophy* FindLocalTrophy(int id) const;
    std::string TrophyName(int id) const;
    std::string NpCommId() const;

    std::filesystem::path user_dir_;
    LeaderboardHooks hooks_;
    std::shared_ptr<leaderboards::AnswerCache> cache_ = std::make_shared<leaderboards::AnswerCache>();
    std::vector<Wanted> wanted_;
    leaderboards::Tab tab_ = leaderboards::Tab::kPlayers;
    leaderboards::Board player_board_ = leaderboards::Board::kStagesCleared;
    leaderboards::Board boss_board_ = leaderboards::Board::kMostWins;
    leaderboards::Board trophy_board_ = leaderboards::Board::kTrophyCollection;
    leaderboards::Board character_board_ = leaderboards::Board::kCharacterLevel;
    leaderboards::Board combat_board_ = leaderboards::Board::kTotalDamage;
    std::string combat_character_;
    bool participating_ = true;
    Access access_ = Access::kOnlineOff;
    leaderboards::Filters player_filters_, boss_filters_, trophy_filters_, character_filters_, combat_filters_;
    int player_page_ = 0, boss_page_ = 0, trophy_page_ = 0, character_page_ = 0, combat_page_ = 0;
    Search player_search_, boss_search_, trophy_search_, character_search_, combat_search_;
    // The page last shown for each board group, kept on screen (dimmed) while another filter loads.
    std::optional<leaderboards::RankPage> player_shown_, boss_shown_, trophy_shown_, character_shown_, combat_shown_;
    leaderboards::ShowMe show_me_;
    double not_ranked_until_ = -1.0;
    // The last version mismatch written to the log, so it is written once.
    std::string logged_gate_;
    std::string account_;
    std::shared_ptr<Background> local_job_;
    std::optional<LocalSnapshot> local_;
    int last_frame_ = -10;
    // My Records' ranked levels, by name, class and difficulty: what a character keeps ranking with after an edit.
};

} // namespace dcp
