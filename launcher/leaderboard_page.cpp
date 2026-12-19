#include "leaderboard_page.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>

#include "home_stats.h"
#include "imgui.h"
#include "integrity_badge.h"
#include "loading_view.h"
#include "localization/ui_text.h"
#include "online_client.h"
#include "online_settings.h"
#include "online_view.h"
#include "page_margin.h"
#include "trg/launcher.h"
#include "trg/layout.h"

namespace dcp {
namespace {

using namespace leaderboards;

const ImVec4 kGold(0.98f, 0.79f, 0.30f, 1.0f);
// The Leaderboards read one step larger than the launcher's settings pages: dense tables of names and numbers.
constexpr float kGrow = 1.5f;
constexpr float kBodySize = trg::layout::kTextBody + kGrow;
constexpr float kHelpSize = trg::layout::kTextHelp + kGrow;
constexpr float kLabelSize = trg::layout::kTextLabel + kGrow;
constexpr float kSectionSize = trg::layout::kTextSection + kGrow;
const ImVec4 kSilver(0.80f, 0.83f, 0.88f, 1.0f);
const ImVec4 kBronze(0.84f, 0.55f, 0.32f, 1.0f);
const ImVec4 kPlatinum(0.62f, 0.80f, 1.0f, 1.0f);

const char* kCleanPlayHelp =
    "Competitive Leaderboards show eligible results earned with clean characters. Gold Held uses shared resources' eligibility.";
const char* kNoticeTitle = "Leaderboards are part of Online Play";
const char* kNoticeText =
    "With Leaderboard Participation on, your Online Name, eligible results (stages, level, classes, Boss Battle and combat "
    "statistics and other competitive results), your characters' names, classes and levels, your Gold Held and your trophy "
    "collection appear in public Leaderboards. Results from before you confirm are never published.";
const char* kOfflineText = "Online Play is required to participate in the Leaderboards";
const char* kParticipationOff = "Leaderboard participation is disabled";
const char* kParticipationOffText = "Enable Leaderboard Participation to compete and view global rankings";
constexpr double kNotRankedSeconds = 4.0;

ImVec4 GradeColor(int grade) {
    switch (grade) {
    case 1: return kPlatinum;
    case 2: return kGold;
    case 3: return kSilver;
    case 4: return kBronze;
    default: return ImVec4(0.55f, 0.60f, 0.70f, 1.0f);
    }
}

ImVec4 MedalColor(Medal medal) {
    return medal == Medal::kGold ? kGold : medal == Medal::kSilver ? kSilver : kBronze;
}

ImVec4 Panel(const trg::Theme& t) { return ImVec4(t.panel.x, t.panel.y, t.panel.z, 0.96f); }
ImVec4 Accent(const trg::Theme& t, float alpha) { return ImVec4(t.accent.x, t.accent.y, t.accent.z, alpha); }

void BeginCard(const char* id, const ImVec4& background, const ImVec4& border, float border_width) {
    const float s = ImGui::GetFontSize() / trg::layout::kTextBody;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, border_width * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * s, 10.0f * s));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, background);
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    ImGui::BeginChild("##card", ImVec2(-FLT_MIN, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY |
                          ImGuiChildFlags_NavFlattened);
}

void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
    ImGui::PopID();
}

void Dim(const trg::Ui& ui, const std::string& text) {
    ImGui::PushFont(nullptr, kHelpSize);
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void Title(const trg::Ui& ui, const char* text) {
    ImGui::PushFont(ui.fonts().semibold, kLabelSize);
    ImGui::TextUnformatted(Tr(text));
    ImGui::PopFont();
}

// Two stacked gold coins.
void DrawCoins(ImDrawList* draw, ImVec2 at, float size) {
    const float r = size * 0.32f;
    const ImU32 rim = IM_COL32(150, 104, 24, 255);
    for (int i = 0; i < 2; ++i) {
        const ImVec2 c(at.x + r + float(i) * size * 0.3f, at.y + size - r - float(i) * size * 0.3f);
        draw->AddCircleFilled(c, r, trg::Col(kGold), 16);
        draw->AddCircle(c, r, rim, 16, std::max(1.0f, size * 0.07f));
        draw->AddCircle(c, r * 0.55f, rim, 12, 1.0f);
    }
}

void Star(ImDrawList* draw, ImVec2 center, float radius, ImU32 color) {
    ImVec2 points[10];
    for (int i = 0; i < 10; ++i) {
        const float r = i % 2 ? radius * 0.45f : radius;
        const float a = -1.5707963f + float(i) * 0.6283185f;
        points[i] = ImVec2(center.x + std::cos(a) * r, center.y + std::sin(a) * r);
    }
    draw->AddConcavePolyFilled(points, 10, color);
}

// Rank, star and name columns read left to right; numbers align right.
bool ColumnIsText(Column column) {
    return column == Column::kPlayer || column == Column::kClass || column == Column::kRank || column == Column::kFavorite ||
           column == Column::kCharacter || column == Column::kDifficulty;
}

template <size_t N>
bool PickChoice(const char* id, const char* tooltip, const Choice (&list)[N], int& index, int first = 0) {
    bool changed = false;
    index = std::clamp(index, first, int(N) - 1);
    if (ImGui::BeginCombo(id, Tr(list[index].label), ImGuiComboFlags_HeightLarge)) {
        for (int i = first; i < int(N); ++i) {
            const bool selected = i == index;
            if (trg::Selectable(Tr(list[i].label), selected)) {
                changed = i != index;
                index = i;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tr(tooltip));
    return changed;
}

// Filters side by side at one height, wrapping to a new line only when the next one does not fit.
class FlowRow {
public:
    FlowRow(float avail, float gap) : avail_(avail), gap_(gap) {}
    void Item(float width) {
        width = std::min(width, avail_);
        if (!first_ && used_ + gap_ + width <= avail_ + 0.5f) {
            ImGui::SameLine(0.0f, gap_);
            used_ += gap_ + width;
        } else {
            used_ = width;
        }
        first_ = false;
        ImGui::SetNextItemWidth(width);
    }
    float Left() const { return std::max(0.0f, avail_ - used_ - gap_); }

private:
    float avail_, gap_, used_ = 0;
    bool first_ = true;
};

std::string CountText(int64_t value) {
    return home::FormatCount(value, localization::PortugueseBrazilSelected());
}

std::string Optional(const std::optional<int64_t>& value) {
    return value ? CountText(*value) : std::string("--");
}

void RightAligned(const std::string& text, const ImVec4& color) {
    const float width = ImGui::CalcTextSize(text.c_str()).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - width));
    ImGui::TextColored(color, "%s", text.c_str());
}

void PushTable(const trg::Theme& t) {
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, ImVec4(t.text.x, t.text.y, t.text.z, 0.035f));
    const float s = ImGui::GetFontSize() / trg::layout::kTextBody;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(7.0f * s, 4.0f * s));
}

void PopTable() {
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
}

constexpr ImGuiTableFlags kTableFlags =
    ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_NoSavedSettings;

// A data table wider than a narrow screen scrolls sideways by itself; the page around it never does. True when
// EndSideways has a child to close.
bool BeginSideways(const char* id, float least) {
    const float width = trg::TouchTableSize(least).x;
    if (width <= 0.0f) return false;
    ImGui::SetNextWindowContentSize(ImVec2(width, 0.0f));
    ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_HorizontalScrollbar);
    return true;
}

void EndSideways(bool open) {
    if (open) ImGui::EndChild();
}

} // namespace

struct LeaderboardPage::Background {
    std::mutex mutex;
    bool done = false;
    std::optional<LocalSnapshot> result;
};

bool AttentionCard(trg::Ui& ui, const char* id, const char* title, const char* text, const char* button) {
    const trg::Theme& t = ui.theme();
    BeginCard(id, Panel(t), Accent(t, 0.85f), 1.5f);
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    ImGui::TextWrapped("%s", Tr(title));
    ImGui::PopFont();
    if (text && *text) {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("%s", Tr(text));
        ImGui::PopStyleColor();
    }
    ImGui::Dummy(ImVec2(0, 2.0f * ui.scale()));
    const bool pressed = ui.AccentButton(button, ImVec2(0, 0));
    EndCard();
    ui.Spacer(4);
    return pressed;
}

bool DrawLeaderboardsNotice(trg::Ui& ui) {
    return AttentionCard(ui, "leaderboards-notice", kNoticeTitle, kNoticeText, "Confirm");
}

LeaderboardPage::LeaderboardPage(std::filesystem::path user_dir, LeaderboardHooks hooks)
    : user_dir_(std::move(user_dir)), hooks_(std::move(hooks)) {}

LeaderboardPage::~LeaderboardPage() = default;

LeaderboardPage::Access LeaderboardPage::AccessNow(bool online_on) const {
    if (!online_on) return Access::kOnlineOff;
    OnlineClient* client = hooks_.client ? hooks_.client() : nullptr;
    if (!client) return Access::kConnecting;
    const OnlineClient::State& state = client->state();
    switch (state.link) {
    case OnlineClient::Link::kUnreachable: return Access::kUnreachable;
    case OnlineClient::Link::kUp: return state.leaderboards >= 1 ? Access::kReady : Access::kUnsupported;
    default: return Access::kConnecting;
    }
}

int LeaderboardPage::ServerVersion() const {
    OnlineClient* client = hooks_.client ? hooks_.client() : nullptr;
    return client ? client->state().leaderboards : 0;
}

void LeaderboardPage::Want(const std::string& key, const char* op, net::Json body) {
    wanted_.push_back({key, op, std::move(body)});
}

// One request in flight: the first wanted key that is due goes, in the order the visible tab asked for them.
void LeaderboardPage::SendWanted(double now) {
    std::vector<Wanted> wanted;
    wanted.swap(wanted_);
    cache_->Expire(now);
    OnlineClient* client = hooks_.client ? hooks_.client() : nullptr;
    if (!client || cache_->Busy()) return;
    for (Wanted& w : wanted) {
        if (!cache_->Due(w.key, now)) continue;
        std::weak_ptr<AnswerCache> cache = cache_;
        const std::string key = w.key;
        const std::string op = w.op;
        if (client->Call(w.op, std::move(w.body), [cache, key, op](const net::LobbyMessage& message) {
                const std::shared_ptr<AnswerCache> answers = cache.lock();
                if (!answers) return;
                const double at = ImGui::GetTime();
                if (message.code == "ok") {
                    answers->Answer(key, message.body, at);
                    return;
                }
                std::printf("Leaderboards: %s answered %s\n", op.c_str(), message.code.c_str());
                answers->Fail(key, message.code, at, message.body["retry_ms"].as_int());
            })) {
            cache_->Begin(key, now);
        }
        return;
    }
}

void LeaderboardPage::LoadLocal() {
    if (local_job_ || !hooks_.local_loader) return;
    std::function<LocalSnapshot()> load = hooks_.local_loader();
    if (!load) return;
    auto job = std::make_shared<Background>();
    local_job_ = job;
    std::thread([job, load = std::move(load)] {
        LocalSnapshot snapshot = load();
        std::lock_guard<std::mutex> lock(job->mutex);
        job->result = std::move(snapshot);
        job->done = true;
    }).detach();
}

void LeaderboardPage::PollLocal() {
    if (!local_job_) return;
    std::lock_guard<std::mutex> lock(local_job_->mutex);
    if (!local_job_->done) return;
    local_ = std::move(local_job_->result);
    local_job_.reset();
}

void LeaderboardPage::InvalidateLocal() {
    local_job_.reset();
    local_.reset();
    last_frame_ = -10;
}

std::string LeaderboardPage::NpCommId() const {
    return local_ && local_->trophies ? local_->trophies->np_comm_id : std::string();
}

const LocalTrophy* LeaderboardPage::FindLocalTrophy(int id) const {
    if (!local_ || !local_->trophies) return nullptr;
    for (const LocalTrophy& t : local_->trophies->trophies)
        if (t.id == id) return &t;
    return nullptr;
}

std::string LeaderboardPage::TrophyName(int id) const {
    const LocalTrophy* t = FindLocalTrophy(id);
    if (!t || t->name.empty()) return TrValue("Trophy " + std::to_string(id));
    return t->name;
}

void LeaderboardPage::Draw(trg::Ui& ui) {
    const double now = ImGui::GetTime();
    const int frame = ImGui::GetFrameCount();
    if (frame > last_frame_ + 1) LoadLocal();
    last_frame_ = frame;
    PollLocal();

    const bool online_on = ResolveOnlinePlay(ui.settings().GetBool(kOnlineEnabledKey, false)).on;
    participating_ = ui.settings().GetBool(kLeaderboardParticipationKey, true);
    const Access access = AccessNow(online_on);
    access_ = access;
    OnlineClient* client = hooks_.client ? hooks_.client() : nullptr;
    const std::string account = online_on && client ? client->state().account : std::string();
    if (!online_on || (!account.empty() && account != account_)) {
        if (!account_.empty() || !online_on) cache_->Clear();
        account_ = account;
        player_shown_.reset();
        boss_shown_.reset();
        trophy_shown_.reset();
        character_shown_.reset();
        combat_shown_.reset();
    }

    KeepClearOfScrollbar(std::floor(trg::layout::kContentPadding * ui.scale()));
    ImGui::PushFont(nullptr, kBodySize);
    DrawBanner(ui, access, online_on, participating_);
    DrawTop(ui, access);
    DrawTabs(ui, access, now);
    switch (tab_) {
    case Tab::kPlayers: DrawPlayers(ui, now); break;
    case Tab::kCharacters: DrawCharacters(ui, now); break;
    case Tab::kTrophies: DrawTrophies(ui, now); break;
    case Tab::kCombat: DrawCombat(ui, now); break;
    case Tab::kBossBattle: DrawBossBattle(ui, now); break;
    case Tab::kCommunity: DrawCommunity(ui, now); break;
    case Tab::kMyRecords: DrawMyRecords(ui, now); break;
    }
    if (access == Access::kReady) {
        Want("summary", "leaderboards.summary", net::Json::Object());
        SendWanted(now);
    } else {
        wanted_.clear();
    }
    ImGui::PopFont();
    ui.EndRows();
}

void LeaderboardPage::DrawBanner(trg::Ui& ui, Access, bool online_on, bool participating) {
    if (!online_on) {
        if (AttentionCard(ui, "leaderboards-offline", kOfflineText, nullptr, "Go to Online") && hooks_.open_online_page) {
            hooks_.open_online_page();
        }
        return;
    }
    if (!participating) {
        if (AttentionCard(ui, "leaderboards-participation", kParticipationOff, kParticipationOffText, "Enable Participation") &&
            hooks_.enable_participation) {
            hooks_.enable_participation();
            cache_->Clear();
        }
        return;
    }
    if (!LeaderboardsConfirmed(ui.settings()) && DrawLeaderboardsNotice(ui) && hooks_.confirm_notice) hooks_.confirm_notice();
}

void LeaderboardPage::DrawCards(trg::Ui& ui, const std::vector<std::pair<std::string, std::string>>& cards, int columns) {
    if (cards.empty()) return;
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    const float width = ImGui::GetContentRegionAvail().x;
    columns = std::max(1, std::min(columns, width < 520.0f * s ? 2 : columns));
    const float gap = 6.0f * s, pad = 8.0f * s;
    const float card_w = (width - gap * float(columns - 1)) / float(columns);
    ImGui::PushFont(ui.fonts().bold, kLabelSize + 3.0f);
    ImFont* number_font = ImGui::GetFont();
    const float number_h = ImGui::GetFontSize();
    ImGui::PopFont();
    ImGui::PushFont(ui.fonts().regular, kHelpSize);
    ImFont* label_font = ImGui::GetFont();
    const float label_h = ImGui::GetFontSize();
    ImGui::PopFont();
    const float card_h = std::round(pad * 2 + number_h + 2.0f * s + label_h);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const int count = int(cards.size());
    for (int i = 0; i < count; ++i) {
        const ImVec2 min(std::floor(origin.x + float(i % columns) * (card_w + gap)),
                         std::floor(origin.y + float(i / columns) * (card_h + gap)));
        const ImVec2 max(std::floor(min.x + card_w), min.y + card_h);
        draw->AddRectFilled(min, max, trg::Col(t.border_panel), 7.0f * s);
        draw->AddRectFilled(ImVec2(min.x + 1, min.y + 1), ImVec2(max.x - 1, max.y - 1), trg::Col(Panel(t)), 7.0f * s);
        draw->PushClipRect(min, max, true);
        const bool known = cards[size_t(i)].second != "--";
        draw->AddText(number_font, number_h, ImVec2(min.x + pad, min.y + pad), trg::Col(known ? t.accent : t.dim),
                      cards[size_t(i)].second.c_str());
        draw->AddText(label_font, label_h, ImVec2(min.x + pad, min.y + pad + number_h + 2.0f * s), trg::Col(t.text, 0.72f),
                      Tr(cards[size_t(i)].first.c_str()));
        draw->PopClipRect();
    }
    const int rows = (count + columns - 1) / columns;
    ImGui::Dummy(ImVec2(width, float(rows) * card_h + float(rows - 1) * gap));
    ui.Spacer(4);
}

void LeaderboardPage::DrawTop(trg::Ui& ui, Access access) {
    if (access != Access::kReady || !participating_) return;
    const AnswerCache::Entry* entry = cache_->Find("summary");
    const Summary s = entry && entry->body ? ParseSummary(*entry->body) : Summary{};
    const bool loading = !entry || (!entry->body && entry->loading);
    const auto value = [&](const std::optional<int64_t>& v) { return loading ? std::string("...") : Optional(v); };
    std::vector<std::pair<std::string, std::string>> cards = {{"Players Online", value(s.online_players)},
                                                              {"Ranked Players", value(s.ranked_players)}};
    if (ServerVersion() >= 2) {
        cards.push_back({"Stages Cleared", value(s.stages_cleared)});
        cards.push_back({"Trophies Shared", value(s.trophies_earned)});
    } else {
        cards.push_back({"Ranked Boss Wins", value(s.ranked_boss_wins)});
    }
    DrawCards(ui, cards, 4);
}

// Pill tabs: plain buttons, so keyboard and controller navigation work as anywhere else.
void LeaderboardPage::DrawTabs(trg::Ui& ui, Access access, double now) {
    ui.EndRows();
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    float row_top = ImGui::GetCursorPosY();
    ImGui::PushFont(ui.fonts().semibold, kHelpSize + 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f * s, 5.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f * s);
    float tabs_right = 0;
    const float left = ImGui::GetCursorPosX();
    for (const Tab tab : kTabs) {
        const bool selected = tab == tab_;
        const float width = ImGui::CalcTextSize(Tr(TabLabel(tab))).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (tab != kTabs[0] && tabs_right + 5.0f * s + width <= right) {
            ImGui::SameLine(0.0f, 5.0f * s);
        } else if (tab != kTabs[0]) {
            ImGui::SetCursorPosX(left);
            row_top = ImGui::GetCursorPosY();
        }
        ImGui::PushID(static_cast<int>(tab));
        ImGui::PushStyleColor(ImGuiCol_Button, selected ? t.accent : t.frame);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, selected ? t.accent_hot : t.frame_hot);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, selected ? t.accent : t.frame_active);
        ImGui::PushStyleColor(ImGuiCol_Text, selected ? t.on_accent : t.text);
        if (ImGui::Button(Tr(TabLabel(tab)))) tab_ = tab;
        ImGui::PopStyleColor(4);
        ImGui::PopID();
        tabs_right = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    if (access == Access::kReady && participating_) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const char* refresh = Tr("Refresh");
        const float button = ImGui::CalcTextSize(refresh).x + style.FramePadding.x * 2.0f;
        std::string status;
        if (cache_->Busy()) status = Tr("Updating...");
        else if (cache_->last_success()) status = TrValue(LobbyUpdatedText(int((now - *cache_->last_success()) / 60.0)));
        ImGui::PushFont(nullptr, kHelpSize);
        const float status_w = ImGui::CalcTextSize(status.c_str()).x;
        ImGui::PopFont();
        const float x = right - button - (status.empty() ? 0.0f : status_w + style.ItemSpacing.x);
        if (x > tabs_right + 12.0f * s) {
            ImGui::SameLine(x);
            ImGui::SetCursorPosY(row_top + 3.0f * s);
            ImGui::PushFont(nullptr, kHelpSize);
            ImGui::TextColored(t.dim, "%s", status.c_str());
            ImGui::PopFont();
            ImGui::SameLine(right - button);
            ImGui::SetCursorPosY(row_top);
            if (ImGui::Button((std::string(refresh) + "###leaderboards_refresh").c_str(), ImVec2(button, 0)) && cache_->Refresh(now)) {
                LoadLocal();
            }
        }
    }
    ui.Spacer(6);
}

void LeaderboardPage::DrawLoading(trg::Ui& ui, const char* text) {
    ImGui::BeginChild("##loading", ImVec2(-FLT_MIN, 120.0f * ui.scale()), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav);
    DrawLoadingView(ui, text);
    ImGui::EndChild();
}

// Everything that keeps a ranking tab from showing data, in plain words; true when the tab stops here.
bool LeaderboardPage::DrawTabGate(trg::Ui& ui, Access access) {
    const auto state = [&](const char* title, const char* text) {
        ui.Spacer(8);
        Title(ui, title);
        if (text) Dim(ui, Tr(text));
        return true;
    };
    switch (access) {
    case Access::kOnlineOff: return state("Online Play is off", nullptr);
    case Access::kConnecting: DrawLoading(ui, "Connecting..."); return true;
    case Access::kUnreachable: return state("Connection failed", "The online service cannot be reached right now.");
    case Access::kUnsupported: return state("Unsupported server version", "This online service does not offer Leaderboards yet.");
    case Access::kReady: break;
    }
    if (!participating_) return state("Leaderboard participation is disabled", nullptr);
    OnlineClient* client = hooks_.client ? hooks_.client() : nullptr;
    if (client && client->state().leaderboards >= 3 && !client->state().participation_synced) {
        DrawLoading(ui, "Loading...");
        return true;
    }
    return DrawVersionGate(ui, TabNeedsVersion(tab_), TabLabel(tab_));
}

// A tab or board the lobby is too old for: said plainly with both versions, written to the log once, and the link signs
// in again from time to time in case the lobby was updated after it greeted it.
bool LeaderboardPage::DrawVersionGate(trg::Ui& ui, int needed, const char* what) {
    const int version = ServerVersion();
    if (version >= needed) return false;
    if (OnlineClient* client = hooks_.client ? hooks_.client() : nullptr) client->NeedLeaderboards(needed, ImGui::GetTime());
    const std::string gate = std::string(what) + "|" + std::to_string(version);
    if (gate != logged_gate_) {
        logged_gate_ = gate;
        std::printf("Leaderboards: %s needs leaderboards capability %d; the lobby answered %d\n", what, needed, version);
    }
    ui.Spacer(8);
    Title(ui, "Unsupported server version");
    Dim(ui, Tr("This online service needs an update for this tab."));
    Dim(ui, TrValue("Online service version " + std::to_string(version)) + "  \xC2\xB7  " +
                TrValue("Needed: " + std::to_string(needed)));
    return true;
}

bool LeaderboardPage::DrawAnswerState(trg::Ui& ui, const std::string& key, const AnswerCache::Entry* entry, double now) {
    if (!entry || (entry->loading && !entry->body)) {
        DrawLoading(ui, "Loading...");
        return true;
    }
    if (entry->error.empty()) return !entry->body;
    const auto retry_line = [&] {
        if (entry->failure == AnswerCache::Failure::kLimited) {
            Dim(ui, TrValue("Trying again in " + std::to_string(int(std::ceil(std::max(0.0, entry->retry_at - now)))) + " s"));
        } else if (entry->retry_at < 1e17) {
            Dim(ui, Tr("Trying again..."));
        } else if (entry->failure != AnswerCache::Failure::kRefused && ImGui::Button(Tr("Retry"))) {
            cache_->Retry(key);
        }
    };
    if (entry->body) {
        ImGui::PushFont(nullptr, kHelpSize);
        ImGui::TextColored(ui.theme().warn_dot, "%s", Tr("Update failed. Showing the last data."));
        ImGui::PopFont();
        ImGui::SameLine();
        retry_line();
        return false;
    }
    const std::string& code = entry->error;
    const char* title = code == "not_participating"                          ? "Leaderboard participation is disabled"
                        : entry->failure == AnswerCache::Failure::kLimited      ? "Too many requests"
                        : entry->failure == AnswerCache::Failure::kRefused      ? "Unsupported server version"
                        : code == "unavailable" || code == "internal"           ? "Server unavailable"
                                                                                : "Connection failed";
    ui.Spacer(8);
    ImGui::PushFont(ui.fonts().semibold, kLabelSize);
    ImGui::TextColored(ui.theme().warn_dot, "%s", Tr(title));
    ImGui::PopFont();
    retry_line();
    return true;
}

void LeaderboardPage::DrawPlayers(trg::Ui& ui, double now) {
    if (DrawTabGate(ui, access_)) return;
    DrawBoard(ui, kPlayerBoards, std::size(kPlayerBoards), player_board_, player_filters_, player_page_, player_search_,
              player_shown_, now);
}

void LeaderboardPage::DrawCharacters(trg::Ui& ui, double now) {
    if (DrawTabGate(ui, access_)) return;
    DrawBoard(ui, kCharacterBoards, std::size(kCharacterBoards), character_board_, character_filters_, character_page_,
              character_search_, character_shown_, now);
    Dim(ui, Tr("Levels from each player's synced saves, All Time. A character ranks with the level it reached while its "
               "save was clean."));
}

void LeaderboardPage::DrawBossBattle(trg::Ui& ui, double now) {
    if (DrawTabGate(ui, access_)) return;
    DrawBoard(ui, kBossBoards, std::size(kBossBoards), boss_board_, boss_filters_, boss_page_, boss_search_, boss_shown_, now);
}

void LeaderboardPage::DrawCombat(trg::Ui& ui, double now) {
    if (DrawTabGate(ui, access_)) return;
    Title(ui, BoardLabel(combat_board_));
    DrawBoard(ui, kCombatBoards, std::size(kCombatBoards), combat_board_, combat_filters_, combat_page_, combat_search_,
              combat_shown_, now);
    Dim(ui, Tr(BoardHelp(combat_board_)));
}

void LeaderboardPage::DrawBoard(trg::Ui& ui, const Board* boards, size_t count, Board& board, Filters& filters, int& page,
                                Search& search, std::optional<RankPage>& shown, double now) {
    const float s = ui.scale();
    const Filters before = filters;
    const Board before_board = board;
    FlowRow row(ImGui::GetContentRegionAvail().x, 6.0f * s);
    if (count > 1) {
        row.Item(230.0f * s);
        if (ImGui::BeginCombo("##board", Tr(BoardLabel(board)), ImGuiComboFlags_HeightLarge)) {
            for (size_t i = 0; i < count; ++i) {
                if (boards[i] == Board::kFightAllFastest) ImGui::Separator();
                if (trg::Selectable(Tr(BoardLabel(boards[i])), boards[i] == board)) board = boards[i];
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tr(BoardHelp(boards[i])));
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tr(BoardHelp(board)));
    }
    if (BoardUsesBoss(board)) {
        row.Item(150.0f * s);
        PickChoice("##boss", "Boss", kBossChoices, filters.boss, BoardNeedsBoss(board) ? 1 : 0);
    }
    if (board != Board::kTrophyCollection && !BoardIsSnapshot(board)) {
        row.Item(120.0f * s);
        PickChoice("##period", "Period", kPeriods, filters.period);
    }
    if (BoardUsesClass(board)) {
        row.Item(130.0f * s);
        PickChoice("##class", "Class", kClasses, filters.klass);
    }
    if (BoardUsesDifficulty(board)) {
        row.Item(130.0f * s);
        PickChoice("##difficulty", "Difficulty", kDifficulties, filters.difficulty);
    }
    if (BoardUsesBossFilters(board)) {
        row.Item(130.0f * s);
        PickChoice("##difficulty", "Difficulty", kDifficulties, filters.difficulty, BoardIsTimed(board) ? 1 : 0);
        row.Item(140.0f * s);
        PickChoice("##mode", "Play Mode", kModes, filters.mode, BoardIsTimed(board) ? 1 : 0);
    }
    row.Item(100.0f * s);
    PickChoice("##scope", "Scope", kScopes, filters.scope);
    row.Item(std::max(150.0f * s, row.Left()));
    const char* hint = board == Board::kCharacterLevel || IsCombatBoard(board) ? "Search player or character"
                                                                              : "Search player";
    if (ImGui::InputTextWithHint("##search", Tr(hint), search.text, sizeof(search.text))) search.edited_at = now;
    const bool done = ImGui::IsItemDeactivatedAfterEdit();
    if (search.edited_at >= 0 && (done || now - search.edited_at > 0.5)) {
        std::string text = search.text;
        text.erase(0, text.find_first_not_of(' '));
        const size_t last = text.find_last_not_of(' ');
        text.erase(last == std::string::npos ? 0 : last + 1);
        search.applied = text;
        search.edited_at = -1;
    }
    filters = Normalize(board, filters);
    if (!(filters == before) || board != before_board) {
        page = 0;
        if (board != before_board) shown.reset();
    }
    const std::string np = NpCommId();
    if (!search.applied.empty()) DrawSearchStatus(ui, shown, page, search);

    if (DrawVersionGate(ui, BoardNeedsVersion(board), BoardLabel(board))) return;
    const float line_top = ImGui::GetCursorPosY();
    const bool competitive = board != Board::kTrophyCollection;
    ImGui::PushFont(ui.fonts().semibold, kHelpSize);
    if (competitive) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float line = ImGui::GetTextLineHeight();
        const float mark = std::round(std::min(line, 12.0f * s));
        DrawShield(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + (line - mark) * 0.5f), mark, trg::Col(ui.theme().good_dot));
        ImGui::Dummy(ImVec2(mark, line));
        ImGui::SameLine(0.0f, 5.0f * s);
    }
    ImGui::TextColored(competitive ? ui.theme().good_dot : ui.theme().dim, "%s",
                       Tr(competitive ? "Clean Play Only" : "Shared collections, older trophies included"));
    ImGui::PopFont();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tr(competitive ? kCleanPlayHelp : BoardHelp(board)));
    if (DrawShowMe(ui, line_top, now) && shown) {
        if (shown->my_page) {
            search = Search{};
            page = *shown->my_page;
            show_me_.Request(RankingsKey(board, filters, page, np, ""));
        } else {
            not_ranked_until_ = now + kNotRankedSeconds;
        }
    }

    const std::string key = RankingsKey(board, filters, page, np, search.applied);
    show_me_.Follow(key);
    Want(key, "leaderboards.rankings", RankingsBody(board, filters, page, np, search.applied));
    const AnswerCache::Entry* entry = cache_->Find(key);
    const std::optional<RankPage> current = entry && entry->body ? ParseRankPage(*entry->body) : std::nullopt;
    if (current) shown = current;
    const bool updating = !current && entry && entry->loading && shown;
    if (!current && !updating && DrawAnswerState(ui, key, entry, now)) return;
    if (current) DrawAnswerState(ui, key, entry, now);
    if (!shown) return;
    if (shown->rows.empty() && current) {
        ui.Spacer(8);
        ImGui::PushFont(ui.fonts().semibold, 0.0f);
        ImGui::TextUnformatted(Tr(!search.applied.empty() ? "No player matches this search."
                                  : filters.scope == 1     ? "None of your friends is ranked here yet."
                                                           : "No ranked players yet."));
        ImGui::PopFont();
        if (search.applied.empty() && filters.scope == 0) Dim(ui, Tr(BoardEmptyHint(board)));
        return;
    }
    const int scroll_row = show_me_.Take(key, current);
    if (scroll_row == ShowMe::kNotRanked) not_ranked_until_ = now + kNotRankedSeconds;
    DrawTable(ui, board, filters, *shown, !current, scroll_row);
    if (!shown->search) DrawPager(ui, board, *shown, page);
}

// Show Me, a normal button with the gold star of the player's own rows, at the right end of the Clean Play Only line;
// true when pressed. The note for a player not ranked here stays a few seconds to its left.
bool LeaderboardPage::DrawShowMe(trg::Ui& ui, float line_top, double now) {
    const char* label = Tr("Show Me");
    const float s = ui.scale();
    const float star = std::round(12.0f * s), gap = std::round(6.0f * s);
    const float width = star + gap + ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    const float right = ImGui::GetContentRegionMax().x;
    if (now < not_ranked_until_) {
        const char* note = Tr("You are not ranked in this category yet");
        ImGui::PushFont(nullptr, kHelpSize);
        const float note_w = ImGui::CalcTextSize(note).x;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), right - width - note_w - 12.0f * ui.scale()));
        ImGui::SetCursorPosY(line_top + std::floor((ImGui::GetFrameHeight() - ImGui::GetTextLineHeight()) * 0.5f));
        ImGui::TextColored(ui.theme().dim, "%s", note);
        ImGui::PopFont();
    }
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), right - width));
    ImGui::SetCursorPosY(line_top);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::Button("##show_me", ImVec2(width, 0));
    const float height = ImGui::GetItemRectSize().y, middle = at.y + std::floor(height * 0.5f);
    const float left = at.x + ImGui::GetStyle().FramePadding.x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    Star(draw, ImVec2(left + star * 0.5f, middle), star * 0.5f, trg::Col(ui.theme().accent));
    const ImVec2 text = ImGui::CalcTextSize(label);
    draw->AddText(ImVec2(left + star + gap, middle - std::floor(text.y * 0.5f)), ImGui::GetColorU32(ImGuiCol_Text), label);
    return pressed;
}

// The search's result count and Clear Search, right under the search field and only while a search is active.
void LeaderboardPage::DrawSearchStatus(trg::Ui& ui, const std::optional<RankPage>& shown, int& page, Search& search) {
    const char* clear = Tr("Clear search");
    const float button = ImGui::CalcTextSize(clear).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    std::string status = Tr("Searching...");
    if (shown && shown->search) {
        status = shown->total == 0 ? std::string(Tr("No matches"))
                                   : TrValue(CountText(shown->total) + (shown->total == 1 ? " match" : " matches"));
    }
    ImGui::PushFont(nullptr, kHelpSize);
    const float status_w = ImGui::CalcTextSize(status.c_str()).x;
    ImGui::PopFont();
    const float right = ImGui::GetContentRegionMax().x;
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right - button - status_w - 10.0f * ui.scale()));
    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(nullptr, kHelpSize);
    ImGui::TextColored(ui.theme().dim, "%s", status.c_str());
    ImGui::PopFont();
    ImGui::SameLine(right - button);
    if (ImGui::Button(clear, ImVec2(button, 0))) {
        search = Search{};
        page = 0;
    }
}

void LeaderboardPage::DrawGradeCup(ImVec2 at, float size, int grade) {
    const int pixels = int(size * std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f) + 0.5f);
    const ImTextureID texture = hooks_.icon_texture ? hooks_.icon_texture(kTrophyCupIcon, pixels) : ImTextureID{};
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (texture != ImTextureID{}) {
        draw->AddImage(ImTextureRef(texture), at, ImVec2(at.x + size, at.y + size), ImVec2(0, 0), ImVec2(1, 1),
                       trg::Col(GradeColor(grade)));
    } else {
        draw->AddCircleFilled(ImVec2(at.x + size * 0.5f, at.y + size * 0.5f), size * 0.4f, trg::Col(GradeColor(grade)));
    }
}

// The SVG medal: its coin in the medal's colour and its numeral in dark ink; a drawn coin when the icons are missing.
void LeaderboardPage::DrawMedal(ImVec2 at, float size, Medal medal) {
    const int index = medal == Medal::kGold ? 0 : medal == Medal::kSilver ? 1 : 2;
    const int pixels = int(size * std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f) + 0.5f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImTextureID coin = hooks_.icon_texture ? hooks_.icon_texture(kMedalCoin[index], pixels) : ImTextureID{};
    const ImTextureID number = hooks_.icon_texture ? hooks_.icon_texture(kMedalNumber[index], pixels) : ImTextureID{};
    const ImVec2 end(at.x + size, at.y + size);
    const ImU32 ink = IM_COL32(30, 26, 20, 255);
    if (coin != ImTextureID{} && number != ImTextureID{}) {
        draw->AddImage(ImTextureRef(coin), at, end, ImVec2(0, 0), ImVec2(1, 1), trg::Col(MedalColor(medal)));
        draw->AddImage(ImTextureRef(number), at, end, ImVec2(0, 0), ImVec2(1, 1), ink);
        return;
    }
    const ImVec2 center(at.x + size * 0.5f, at.y + size * 0.5f);
    draw->AddCircleFilled(center, size * 0.46f, trg::Col(MedalColor(medal)), 24);
    const std::string text = std::to_string(index + 1);
    const ImVec2 extent = ImGui::CalcTextSize(text.c_str());
    draw->AddText(ImVec2(center.x - extent.x * 0.5f, center.y - extent.y * 0.5f), ink, text.c_str());
}

bool LeaderboardPage::DrawClassFace(const std::string& klass, float size) {
    const int index = ClassIndex(klass);
    if (index < 0 || !hooks_.class_face) return false;
    const int pixels = int(size * std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f) + 0.5f);
    const ImTextureID texture = hooks_.class_face(index, pixels);
    if (texture == ImTextureID{}) return false;
    ImGui::Image(ImTextureRef(texture), ImVec2(size, size));
    return true;
}

void LeaderboardPage::DrawTable(trg::Ui& ui, Board board, const Filters& filters, const RankPage& page, bool stale,
                                int scroll_row) {
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    const std::vector<Column> columns = ColumnsFor(board, filters);
    int count = 0;
    for (const Column c : columns) count += c == Column::kTrophyGrades ? 4 : 1;
    if (stale) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.5f);
    PushTable(t);
    const float cup = std::round(16.0f * s);
    const float face = std::round(24.0f * s);
    const float medal = std::round(24.0f * s);
    const bool sideways = BeginSideways("##ranking_wide", 600.0f);
    if (ImGui::BeginTable("##ranking", count, kTableFlags)) {
        for (const Column column : columns) {
            if (column == Column::kCombat) {
                const float label = ImGui::CalcTextSize(Tr(ColumnLabel(column, board))).x;
                float width = label;
                for (const RankRow& row : page.rows)
                    if (row.combat) width = std::max(width, ImGui::CalcTextSize(CountText(*row.combat).c_str()).x);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, width + 8.0f * s);
                continue;
            }
            float weight = 0.9f;
            if (column == Column::kRank) weight = 0.5f;
            if (column == Column::kPlayer) weight = 2.4f;
            if (column == Column::kClass) weight = 1.2f;
            if (column == Column::kLevel) weight = 0.55f;
            if (column == Column::kProgress || column == Column::kCompletion) weight = 1.4f;
            if (column == Column::kFavorite || column == Column::kCharacter) weight = 1.5f;
            if (column == Column::kGold) weight = 1.2f;
            const int repeat = column == Column::kTrophyGrades ? 4 : 1;
            for (int i = 0; i < repeat; ++i) ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, repeat > 1 ? 0.45f : weight);
        }
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        ImGui::PushFont(ui.fonts().semibold, kHelpSize);
        for (const Column column : columns) {
            if (column == Column::kTrophyGrades) {
                for (int grade = 1; grade <= 4; ++grade) {
                    ImGui::TableNextColumn();
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    DrawGradeCup(ImVec2(at.x + std::max(0.0f, ImGui::GetContentRegionAvail().x - cup), at.y), cup, grade);
                    ImGui::Dummy(ImVec2(cup, cup));
                }
                continue;
            }
            ImGui::TableNextColumn();
            const char* label = Tr(ColumnLabel(column, board));
            if (ColumnIsText(column)) ImGui::TextColored(t.dim, "%s", label);
            else RightAligned(label, t.dim);
        }
        ImGui::PopFont();
        // One height for every row; each cell centres its content on it, icons and text alike.
        const float row_height = std::round(std::max(ImGui::GetFrameHeight(), std::max(face, medal) + 6.0f * s));
        const float inner = row_height - ImGui::GetStyle().CellPadding.y * 2.0f;
        for (size_t index = 0; index < page.rows.size(); ++index) {
            const RankRow& row = page.rows[index];
            ImGui::TableNextRow(ImGuiTableRowFlags_None, row_height);
            if (row.me) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, trg::Col(Accent(t, 0.10f)));
            if (int(index) == scroll_row) {
                ImGui::TableSetColumnIndex(0);
                ImGui::SetScrollHereY(0.5f);
            }
            const Medal rank_medal = MedalOf(row.rank);
            float top = 0.0f;
            const auto center = [&](float height) { ImGui::SetCursorPosY(top + std::floor((inner - height) * 0.5f)); };
            const auto next = [&] {
                ImGui::TableNextColumn();
                top = ImGui::GetCursorPosY();
            };
            const auto text_line = [&] { center(ImGui::GetTextLineHeight()); };
            for (const Column column : columns) {
                if (column == Column::kTrophyGrades) {
                    const int values[4] = {row.platinum, row.gold, row.silver, row.bronze};
                    for (int i = 0; i < 4; ++i) {
                        next();
                        text_line();
                        RightAligned(std::to_string(values[i]), values[i] ? GradeColor(i + 1) : t.dim);
                    }
                    continue;
                }
                next();
                switch (column) {
                case Column::kRank:
                    if (rank_medal != Medal::kNone) {
                        center(medal);
                        DrawMedal(ImGui::GetCursorScreenPos(), medal, rank_medal);
                        ImGui::Dummy(ImVec2(medal, medal));
                    } else {
                        text_line();
                        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (medal - ImGui::CalcTextSize("00").x) * 0.5f));
                        ImGui::TextColored(t.dim, "%d", row.rank);
                    }
                    break;
                case Column::kPlayer: {
                    if (row.me) {
                        const float star = std::round(12.0f * s);
                        center(star);
                        const ImVec2 at = ImGui::GetCursorScreenPos();
                        Star(ImGui::GetWindowDrawList(), ImVec2(at.x + star * 0.5f, at.y + star * 0.5f), star * 0.5f, trg::Col(t.accent));
                        ImGui::Dummy(ImVec2(star, star));
                        ImGui::SameLine(0.0f, 4.0f * s);
                    }
                    ImGui::PushFont(row.me || rank_medal != Medal::kNone ? ui.fonts().semibold : nullptr, 0.0f);
                    text_line();
                    ImGui::TextColored(row.me ? t.accent : t.text, "%s", row.name.c_str());
                    ImGui::PopFont();
                    if (row.platinum > 0 && board == Board::kTrophyCollection) {
                        ImGui::SameLine(0.0f, 4.0f * s);
                        center(cup);
                        DrawGradeCup(ImGui::GetCursorScreenPos(), cup, 1);
                        ImGui::Dummy(ImVec2(cup, cup));
                    }
                    if (row.friend_ && !row.me) {
                        ImGui::SameLine(0.0f, 6.0f * s);
                        ImGui::PushFont(nullptr, kHelpSize);
                        text_line();
                        ImGui::TextColored(t.dim, "%s", Tr("Friend"));
                        ImGui::PopFont();
                    }
                    break;
                }
                case Column::kClass:
                case Column::kFavorite: {
                    const std::string& klass = column == Column::kClass ? row.klass : row.favorite;
                    if (klass.empty()) {
                        text_line();
                        ImGui::TextColored(t.dim, "--");
                        break;
                    }
                    center(face);
                    if (DrawClassFace(klass, face)) ImGui::SameLine(0.0f, 6.0f * s);
                    const char* name = Tr(ClassLabel(klass));
                    if (ImGui::CalcTextSize(name).x <= ImGui::GetContentRegionAvail().x) {
                        text_line();
                        ImGui::TextUnformatted(name);
                    } else if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", name);
                    }
                    break;
                }
                case Column::kCharacter:
                    center(face);
                    if (DrawClassFace(row.klass, face)) ImGui::SameLine(0.0f, 6.0f * s);
                    ImGui::PushFont(row.me || rank_medal != Medal::kNone ? ui.fonts().semibold : nullptr, 0.0f);
                    text_line();
                    ImGui::TextColored(row.me ? t.accent : t.text, "%s", row.character.c_str());
                    ImGui::PopFont();
                    break;
                case Column::kDifficulty:
                    text_line();
                    if (row.difficulty.empty()) ImGui::TextColored(t.dim, "--");
                    else ImGui::TextUnformatted(Tr(DifficultyLabel(row.difficulty)));
                    break;
                case Column::kGold: {
                    const std::string text = CountText(row.amount);
                    const float coin = std::round(14.0f * s);
                    const float w = ImGui::CalcTextSize(text.c_str()).x + coin + 4.0f * s;
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - w));
                    center(coin);
                    DrawCoins(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), coin);
                    ImGui::Dummy(ImVec2(coin, coin));
                    ImGui::SameLine(0.0f, 4.0f * s);
                    text_line();
                    ImGui::TextColored(kGold, "%s", text.c_str());
                    break;
                }
                case Column::kCombat:
                    text_line();
                    RightAligned(row.combat ? CountText(*row.combat) : "--", row.combat ? t.accent : t.dim);
                    break;
                case Column::kLevel:
                    text_line();
                    RightAligned(row.level > 0 ? std::to_string(row.level) : "--", t.text);
                    break;
                case Column::kWins:
                    text_line();
                    RightAligned(CountText(row.wins), t.accent);
                    break;
                case Column::kClears:
                    text_line();
                    RightAligned(CountText(row.clears), t.accent);
                    break;
                case Column::kCount:
                    text_line();
                    RightAligned(CountText(board == Board::kTrophyHunters || board == Board::kTrophyCollection ? row.total : row.count),
                                 t.accent);
                    break;
                case Column::kTime:
                    text_line();
                    RightAligned(FormatTime(row.ms), rank_medal != Medal::kNone ? MedalColor(rank_medal) : t.accent);
                    break;
                case Column::kDate:
                    text_line();
                    RightAligned(FormatDate(row.at), t.dim);
                    break;
                case Column::kBosses:
                    text_line();
                    RightAligned(std::to_string(row.bosses) + " / " + std::to_string(kBosses), t.text);
                    break;
                case Column::kProgress:
                case Column::kCompletion: {
                    const int bosses = board == Board::kMastery ? row.bosses : row.progress;
                    const bool completion = column == Column::kCompletion;
                    const float fraction = completion ? float(row.completion.value_or(0.0)) : float(bosses) / float(kBosses);
                    const std::string text = completion ? (row.completion ? FormatPercent(*row.completion) : std::string("--"))
                                                        : std::to_string(bosses) + " / " + std::to_string(kBosses);
                    ImGui::PushFont(ui.fonts().semibold, 0.0f);
                    const float value_w = std::max(ImGui::CalcTextSize("100%").x, ImGui::CalcTextSize("20 / 20").x) + 8.0f * s;
                    ImGui::PopFont();
                    const float bar = std::round(8.0f * s);
                    const float bar_w = std::max(10.0f * s, ImGui::GetContentRegionAvail().x - value_w);
                    center(bar);
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, fraction >= 1.0f ? kGold : t.accent);
                    ImGui::PushStyleColor(ImGuiCol_FrameBg, t.frame);
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f * s);
                    ImGui::ProgressBar(fraction, ImVec2(bar_w, bar), "");
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor(2);
                    ImGui::SameLine(0.0f, 0.0f);
                    ImGui::PushFont(ui.fonts().semibold, 0.0f);
                    text_line();
                    RightAligned(text, fraction >= 1.0f ? kGold : t.text);
                    ImGui::PopFont();
                    break;
                }
                case Column::kTrophyGrades: break;
                }
            }
        }
        ImGui::EndTable();
    }
    EndSideways(sideways);
    PopTable();
    if (stale) ImGui::PopStyleVar();
}

void LeaderboardPage::DrawPager(trg::Ui& ui, Board board, const RankPage& page, int& current) {
    ui.Spacer(3);
    const trg::Theme& t = ui.theme();
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(t.dim, "%s", TrValue(CountText(page.total) + " " + RankedNoun(board, page.total)).c_str());
    if (page.pages <= 1) return;
    const ImGuiStyle& style = ImGui::GetStyle();
    const std::string label = std::to_string(page.page + 1) + " / " + std::to_string(page.pages);
    const float arrow = ImGui::GetFrameHeight();
    const float width = arrow * 2.0f + ImGui::CalcTextSize(label.c_str()).x + style.ItemSpacing.x * 2.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - width));
    ImGui::BeginDisabled(page.page <= 0);
    if (ImGui::ArrowButton("##previous", ImGuiDir_Left)) current = std::max(0, page.page - 1);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label.c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(page.page + 1 >= page.pages);
    if (ImGui::ArrowButton("##next", ImGuiDir_Right)) current = page.page + 1;
    ImGui::EndDisabled();
}

void LeaderboardPage::DrawTrophyList(trg::Ui& ui, const char* title, const std::vector<TrophyStat>& list, size_t count,
                                     const char* empty) {
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    Title(ui, title);
    if (list.empty()) {
        Dim(ui, Tr(empty));
        return;
    }
    const float icon = std::round(36.0f * s);
    const float small = std::round(16.0f * s);
    const float bar = std::round(7.0f * s);
    const float line = ImGui::GetTextLineHeight();
    const float block = line + 5.0f * s + bar;
    for (size_t i = 0; i < list.size() && i < count; ++i) {
        const TrophyStat& stat = list[i];
        const LocalTrophy* local = FindLocalTrophy(stat.trophy);
        const int grade = local ? local->grade : stat.grade;
        const bool hidden = local && local->hidden && !local->unlocked;
        ImGui::PushID(int(i));
        const float top = ImGui::GetCursorPosY();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImTextureID texture =
            local && !hidden && hooks_.trophy_icon && !local->icon.empty() ? hooks_.trophy_icon(local->icon) : ImTextureID{};
        if (texture != ImTextureID{}) {
            ImGui::GetWindowDrawList()->AddImageRounded(ImTextureRef(texture), at, ImVec2(at.x + icon, at.y + icon), ImVec2(0, 0),
                                                        ImVec2(1, 1), IM_COL32_WHITE, 5.0f * s);
        } else {
            ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + icon, at.y + icon), trg::Col(t.frame), 5.0f * s);
            DrawGradeCup(ImVec2(at.x + icon * 0.2f, at.y + icon * 0.2f), icon * 0.6f, grade);
        }
        ImGui::Dummy(ImVec2(icon, icon));
        ImGui::SameLine(0.0f, 8.0f * s);
        ImGui::SetCursorPosY(top + std::max(0.0f, std::floor((icon - block) * 0.5f)));
        ImGui::BeginGroup();
        const float width = ImGui::GetContentRegionAvail().x;
        const std::string rate = stat.rate ? FormatPercent(*stat.rate) : std::string("--");
        const std::string players = TrValue(CountText(stat.players) + (stat.players == 1 ? " player" : " players"));
        const std::string right = width > 300.0f * s ? players + "  \xC2\xB7  " + rate : rate;
        const float right_w = ImGui::CalcTextSize(right.c_str()).x;
        const ImVec2 line_at = ImGui::GetCursorScreenPos();
        DrawGradeCup(ImVec2(line_at.x, line_at.y + std::floor((line - small) * 0.5f)), small, grade);
        ImGui::Dummy(ImVec2(small, line));
        ImGui::SameLine(0.0f, 4.0f * s);
        const std::string name = hidden ? std::string(Tr("Hidden Trophy")) : TrophyName(stat.trophy);
        const float room = std::max(0.0f, width - small - 4.0f * s - right_w - 8.0f * s);
        ImGui::PushClipRect(ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetCursorScreenPos().x + room, line_at.y + line), true);
        ImGui::TextUnformatted(Ellipsize(name, 40).c_str());
        ImGui::PopClipRect();
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorScreenPos(ImVec2(line_at.x + width - right_w, line_at.y));
        ImGui::PushFont(ui.fonts().semibold, 0.0f);
        ImGui::TextColored(t.accent, "%s", right.c_str());
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(line_at.x, line_at.y + line + 5.0f * s));
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, GradeColor(grade));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, t.frame);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f * s);
        ImGui::ProgressBar(float(stat.rate.value_or(0.0)), ImVec2(width, bar), "");
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::EndGroup();
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), top + icon + ImGui::GetStyle().ItemSpacing.y));
        ImGui::PopID();
        ui.Spacer(8);
    }
}

void LeaderboardPage::DrawTrophies(trg::Ui& ui, double now) {
    if (DrawTabGate(ui, access_)) return;
    if (!local_) {
        DrawLoading(ui, "Loading...");
        return;
    }
    const std::string np = NpCommId();
    if (np.empty()) {
        Title(ui, "The installed game's trophy list is needed");
        if (ImGui::Button(Tr("View Trophies")) && hooks_.open_trophies_page) hooks_.open_trophies_page();
        return;
    }
    net::Json body = net::Json::Object();
    body.set("np", np);
    const std::string key = "trophies|" + np;
    Want(key, "leaderboards.trophies", body);
    const AnswerCache::Entry* entry = cache_->Find(key);
    const std::optional<TrophyStats> stats = entry && entry->body ? ParseTrophyStats(*entry->body) : std::nullopt;
    DrawCards(ui, {{"Trophy Hunters", stats ? CountText(stats->hunters) : "--"},
                   {"Platinum Players", stats ? CountText(stats->platinum_players) : "--"},
                   {"Average Completion", stats && stats->average_completion ? FormatPercent(*stats->average_completion) : "--"}},
              3);
    DrawBoard(ui, kTrophyBoards, std::size(kTrophyBoards), trophy_board_, trophy_filters_, trophy_page_, trophy_search_,
              trophy_shown_, now);
    ui.Spacer(8);
    if (!stats) {
        DrawAnswerState(ui, key, entry, now);
        return;
    }
    Dim(ui, TrValue("Based on " + CountText(stats->participants) +
                    (stats->participants == 1 ? " synced collection" : " synced collections")));
    ui.Spacer(4);
    const float s = ui.scale();
    const int columns = ImGui::GetContentRegionAvail().x < 640.0f * s ? 1 : 2;
    // The two lists keep a gutter between them, each drawing its bars inside its own column.
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(14.0f * s, 0.0f));
    if (ImGui::BeginTable("##trophy_lists", columns,
                          ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoPadOuterX)) {
        for (int i = 0; i < columns; ++i) ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableNextColumn();
        DrawTrophyList(ui, "Most Earned Trophies", stats->trophies, 5, "No data yet.");
        ImGui::TableNextColumn();
        if (columns == 1) ui.Spacer(6);
        DrawTrophyList(ui, "Rarest Trophies", Rarest(*stats, 5), 5, stats->trophies.empty() ? "No data yet." : "Not enough data yet");
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ui.Spacer(4);
    Title(ui, "Top 10 Most Earned Trophies");
    const float small = std::round(16.0f * s);
    PushTable(ui.theme());
    const bool sideways = BeginSideways("##top_trophies_wide", 480.0f);
    if (ImGui::BeginTable("##top_trophies", 4, kTableFlags)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.4f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        const float row_height = std::round(ImGui::GetFrameHeight());
        const float inner = row_height - ImGui::GetStyle().CellPadding.y * 2.0f;
        const float line = ImGui::GetTextLineHeight();
        for (size_t i = 0; i < stats->trophies.size() && i < 10; ++i) {
            const TrophyStat& stat = stats->trophies[i];
            const LocalTrophy* local = FindLocalTrophy(stat.trophy);
            const bool hidden = local && local->hidden && !local->unlocked;
            ImGui::TableNextRow(ImGuiTableRowFlags_None, row_height);
            const auto cell = [&] {
                ImGui::TableNextColumn();
                const float top = ImGui::GetCursorPosY();
                ImGui::SetCursorPosY(top + std::floor((inner - line) * 0.5f));
                return top;
            };
            cell();
            ImGui::TextColored(ui.theme().dim, "%zu", i + 1);
            const float top = cell();
            ImGui::SetCursorPosY(top + std::floor((inner - small) * 0.5f));
            DrawGradeCup(ImGui::GetCursorScreenPos(), small, local ? local->grade : stat.grade);
            ImGui::Dummy(ImVec2(small, small));
            ImGui::SameLine(0.0f, 5.0f * s);
            ImGui::SetCursorPosY(top + std::floor((inner - line) * 0.5f));
            ImGui::TextUnformatted((hidden ? std::string(Tr("Hidden Trophy")) : TrophyName(stat.trophy)).c_str());
            cell();
            RightAligned(CountText(stat.players), ui.theme().text);
            cell();
            RightAligned(stat.rate ? FormatPercent(*stat.rate) : "--", ui.theme().accent);
        }
        ImGui::EndTable();
    }
    EndSideways(sideways);
    PopTable();
    if (stats->since > 0) Dim(ui, TrValue("Share of players with a synced collection, since " + FormatDate(stats->since)));
}

void LeaderboardPage::DrawBars(trg::Ui& ui, const char* title, const std::vector<std::pair<std::string, int64_t>>& rows,
                               bool faces) {
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    Title(ui, title);
    if (rows.empty()) {
        Dim(ui, Tr("No data yet."));
        ui.Spacer(6);
        return;
    }
    int64_t top = 1;
    for (const auto& row : rows) top = std::max(top, row.second);
    const float face = std::round(26.0f * s);
    for (size_t i = 0; i < rows.size() && i < 6; ++i) {
        ImGui::PushID(int(i));
        if (faces && DrawClassFace(rows[i].first, face)) ImGui::SameLine(0.0f, 6.0f * s);
        ImGui::BeginGroup();
        ImGui::TextUnformatted(Tr(faces ? ClassLabel(rows[i].first) : rows[i].first.c_str()));
        ImGui::SameLine();
        ImGui::PushFont(ui.fonts().semibold, 0.0f);
        RightAligned(CountText(rows[i].second), t.accent);
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(1.0f, 2.0f * s));
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, t.accent);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, t.frame);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f * s);
        ImGui::ProgressBar(float(rows[i].second) / float(top), ImVec2(-FLT_MIN, 7.0f * s), "");
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::EndGroup();
        ImGui::PopID();
        ui.Spacer(6);
    }
    ui.Spacer(6);
}

void LeaderboardPage::DrawCommunity(trg::Ui& ui, double now) {
    if (DrawTabGate(ui, access_)) return;
    Want("community", "leaderboards.community", net::Json::Object());
    const std::string np = NpCommId();
    const std::string trophy_key = "trophies|" + np;
    if (!np.empty() && ServerVersion() >= 3) {
        net::Json body = net::Json::Object();
        body.set("np", np);
        Want(trophy_key, "leaderboards.trophies", body);
    }
    const AnswerCache::Entry* entry = cache_->Find("community");
    if (DrawAnswerState(ui, "community", entry, now)) return;
    const std::optional<Community> c = ParseCommunity(*entry->body);
    if (!c) return;
    const AnswerCache::Entry* summary = cache_->Find("summary");
    const Summary sum = summary && summary->body ? ParseSummary(*summary->body) : Summary{};
    DrawCards(ui, {{"Ranked Boss Wins", Optional(sum.ranked_boss_wins)}, {"Clean Trophy Unlocks", Optional(sum.clean_trophy_unlocks)},
                   {"Boss Battle Parties", CountText(c->active_parties)}, {"Players in Boss Battle", CountText(c->players_in_boss_battle)}},
              4);
    if (c->has_classes) {
        DrawCards(ui, {{"Total Characters", CountText(c->total_characters)},
                       {"Ranked Characters", CountText(c->ranked_characters)},
                       {"Most Played Class", c->most_played_class.empty() ? "--" : Tr(ClassLabel(c->most_played_class))}},
                  3);
        DrawClassShares(ui, "MOST PLAYED CLASSES", c->class_stages);
        Dim(ui, Tr("Percentage of stages played with each class"));
        ui.Spacer(4);
        DrawClassShares(ui, "MOST CREATED CLASSES", c->class_characters);
        Dim(ui, Tr("Percentage of characters created for each class"));
        ui.Spacer(6);
    }
    if (c->combat_damage) {
        DrawCards(ui, {{"Total Damage Dealt", Optional(c->combat_damage)}, {"Enemies Defeated", Optional(c->combat_kills)},
                       {"Critical Hits", Optional(c->combat_crits)}},
                  3);
    }
    const int columns = ImGui::GetContentRegionAvail().x < 640.0f * ui.scale() ? 1 : 2;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(14.0f * ui.scale(), 0.0f));
    if (ImGui::BeginTable("##community", columns,
                          ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoPadOuterX)) {
        for (int i = 0; i < columns; ++i) ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableNextColumn();
        if (!c->has_classes) {
            std::vector<std::pair<std::string, int64_t>> classes;
            for (const NamedCount& n : c->ranked_classes) classes.emplace_back(n.id, n.count);
            DrawBars(ui, "Most Played Classes", classes, true);
        }
        std::vector<std::pair<std::string, int64_t>> difficulties;
        for (const NamedCount& n : c->difficulties) difficulties.emplace_back(DifficultyLabel(n.id), n.count);
        DrawBars(ui, "Boss Battle Difficulties", difficulties, false);
        std::vector<std::pair<std::string, int64_t>> tried;
        for (const NamedCount& n : c->most_played) tried.emplace_back(BossLabel(n.id), n.count);
        DrawBars(ui, "Most Played Bosses", tried, false);
        ImGui::TableNextColumn();
        const AnswerCache::Entry* trophies = cache_->Find(trophy_key);
        const std::optional<TrophyStats> stats = trophies && trophies->body ? ParseTrophyStats(*trophies->body) : std::nullopt;
        if (stats) {
            DrawTrophyList(ui, "Top Trophies", stats->trophies, 5, "No data yet.");
            ui.Spacer(4);
        }
        std::vector<std::pair<std::string, int64_t>> bosses;
        for (const NamedCount& n : c->most_defeated) bosses.emplace_back(BossLabel(n.id), n.count);
        DrawBars(ui, "Most Defeated Bosses", bosses, false);
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    Dim(ui, Tr("Boss Battle figures come from shared statistics, cheats included; ranked counts are clean only."));
}

// Home's class panel with each class's share of its own total; plain bars when the panel is not available.
void LeaderboardPage::DrawClassShares(trg::Ui& ui, const char* title, const std::vector<NamedCount>& counts) {
    const std::vector<ClassShare> shares = ClassShares(counts);
    if (!hooks_.class_panel) {
        std::vector<std::pair<std::string, int64_t>> rows;
        for (const ClassShare& c : shares) rows.emplace_back(c.klass, c.count);
        DrawBars(ui, title, rows, true);
        return;
    }
    std::vector<home::RankedClass> ranked;
    for (const ClassShare& c : shares) ranked.push_back({ClassLabel(c.klass), c.count, c.share});
    hooks_.class_panel(ui, title, ImGui::GetContentRegionAvail().x, ranked);
}

void LeaderboardPage::DrawProfile(trg::Ui& ui, const MyRecords& mine) {
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    BeginCard("profile", Panel(t), t.border_panel, 1.0f);
    const float face = std::round(40.0f * s);
    const std::string& favorite = !mine.favorite.empty() ? mine.favorite : mine.classes.empty() ? mine.favorite : mine.classes[0];
    if (!favorite.empty() && DrawClassFace(favorite, face)) ImGui::SameLine(0.0f, 8.0f * s);
    ImGui::BeginGroup();
    ImGui::PushFont(ui.fonts().bold, kSectionSize);
    ImGui::TextUnformatted(mine.name.c_str());
    ImGui::PopFont();
    if (!mine.favorite.empty()) {
        ImGui::PushFont(nullptr, kHelpSize);
        ImGui::TextColored(t.dim, "%s %s", Tr("Favorite Class:"), Tr(ClassLabel(mine.favorite)));
        ImGui::PopFont();
    }
    ImGui::EndGroup();
    if (mine.players_rank) {
        const std::string rank = "#" + CountText(*mine.players_rank);
        ImGui::PushFont(ui.fonts().bold, kSectionSize);
        const float w = ImGui::CalcTextSize(rank.c_str()).x;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - w));
        ImGui::TextColored(t.accent, "%s", rank.c_str());
        ImGui::PopFont();
    }
    EndCard();
    ui.Spacer(4);
    DrawCards(ui,
              {{"Stages Cleared", CountText(mine.stages_cleared)},
               {"Stages Played", CountText(mine.stages_played)},
               {"Highest Level", mine.best_level > 0 ? std::to_string(mine.best_level) : "--"},
               {"Ranked Boss Wins", CountText(mine.wins)},
               {"Boss Mastery", std::to_string(mine.mastery) + " / " + std::to_string(mine.bosses_total)},
               {"Best Boss Time", mine.best_boss ? FormatTime(mine.best_boss_ms) : "--"},
               {"All 20 Bosses Clears", CountText(mine.fight_all_clears)},
               {"Trophy Collection",
                mine.has_collection ? std::to_string(mine.collection_count) + " / " + std::to_string(mine.collection_total) : "--"}},
              4);
    DrawMyCharacters(ui, mine);
    if (mine.pending > 0) Dim(ui, TrValue(std::to_string(mine.pending) + " result(s) waiting for the other players of the fight."));
    if (!mine.notes.empty()) {
        std::string notes;
        for (const Note& note : mine.notes) {
            notes += (notes.empty() ? "" : "  \xC2\xB7  ") + std::string(Tr(NoteLabel(note.id))) + " " + CountText(note.count);
        }
        Dim(ui, std::string(Tr("Results not ranked:")) + " " + notes);
    }
}

void LeaderboardPage::DrawMyCharacters(trg::Ui& ui, const MyRecords& mine) {
    const trg::Theme& t = ui.theme();
    const float s = ui.scale();
    if (mine.has_gold) {
        ImGui::PushFont(ui.fonts().semibold, 0.0f);
        const float line = ImGui::GetTextLineHeight();
        const float coin = std::round(std::min(line, 18.0f * s));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        DrawCoins(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + (line - coin) * 0.5f), coin);
        ImGui::Dummy(ImVec2(coin, line));
        ImGui::SameLine(0.0f, 6.0f * s);
        ImGui::TextColored(kGold, "%s %s", Tr("Gold Held"), CountText(mine.gold).c_str());
        ImGui::PopFont();
        ImGui::SameLine(0.0f, 10.0f * s);
        DrawIntegrityBadge(ui, mine.gold_integrity, false, leaderboards::IntegrityScope::kShared);
    }
    if (mine.characters.empty()) return;
    ui.Spacer(4);
    Title(ui, "Characters");
    std::vector<int> integrities;
    for (const MyCharacter& c : mine.characters) integrities.push_back(c.integrity.value_or(-1));
    ImGui::PushFont(nullptr, kHelpSize);
    DrawCharacterCounts(ui, integrities);
    ImGui::PopFont();
    PushTable(t);
    const bool sideways = BeginSideways("##my_characters_wide", 480.0f);
    if (ImGui::BeginTable("##my_characters", 4, kTableFlags)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        const float face = std::round(24.0f * s);
        const float row_height = std::round(std::max(ImGui::GetFrameHeight(), face + 6.0f * s));
        const float inner = row_height - ImGui::GetStyle().CellPadding.y * 2.0f;
        float top = 0.0f;
        const auto cell = [&] {
            ImGui::TableNextColumn();
            top = ImGui::GetCursorPosY();
        };
        const auto center = [&](float height) { ImGui::SetCursorPosY(top + std::floor((inner - height) * 0.5f)); };
        for (const MyCharacter& c : mine.characters) {
            ImGui::TableNextRow(ImGuiTableRowFlags_None, row_height);
            cell();
            center(face);
            if (DrawClassFace(c.klass, face)) ImGui::SameLine(0.0f, 6.0f * s);
            center(ImGui::GetTextLineHeight());
            ImGui::TextUnformatted(c.name.c_str());
            cell();
            center(ImGui::GetTextLineHeight());
            ImGui::TextColored(t.dim, "%s", c.difficulty.empty() ? "--" : Tr(DifficultyLabel(c.difficulty)));
            cell();
            center(ImGui::GetTextLineHeight());
            RightAligned(TrValue("Lv " + std::to_string(c.level)), t.text);
            cell();
            center(ImGui::GetTextLineHeight());
            DrawIntegrityBadge(ui, c.integrity, false);
        }
        ImGui::EndTable();
    }
    EndSideways(sideways);
    PopTable();
}

void LeaderboardPage::DrawLocal(trg::Ui& ui, const MyRecords* mine) {
    const LocalRecords& local = local_->records;
    if (!ImGui::CollapsingHeader(Tr("Local Records"))) return;
    ui.Spacer(4);
    DrawCards(ui,
              {{"Boss Wins", CountText(local.wins)},
               {"Boss Mastery", std::to_string(local.mastery) + " / " + std::to_string(kBosses)},
               {"All 20 Bosses Clears", CountText(local.clears)}},
              3);
    Dim(ui, Tr("Every result on this PC, cheats included. Only eligible results rank."));
    if (!local.found) return;
    const trg::Theme& t = ui.theme();
    PushTable(t);
    const bool sideways = BeginSideways("##personal_wide", 480.0f);
    if (ImGui::BeginTable("##personal", 4, kTableFlags)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        ImGui::PushFont(ui.fonts().semibold, kHelpSize);
        const char* heads[] = {"Boss", "Local Best", "Ranked Best", "Wins"};
        for (int i = 0; i < 4; ++i) {
            ImGui::TableNextColumn();
            if (i == 0) ImGui::TextColored(t.dim, "%s", Tr(heads[i]));
            else RightAligned(Tr(heads[i]), t.dim);
        }
        ImGui::PopFont();
        for (const LocalBoss& boss : local.bosses) {
            const RankedBoss* ranked = nullptr;
            if (mine)
                for (const RankedBoss& r : mine->bosses)
                    if (r.boss == boss.boss) ranked = &r;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Tr(BossLabel(boss.boss)));
            ImGui::TableNextColumn();
            RightAligned(FormatTime(boss.best_ms ? int64_t(boss.best_ms) : -1), t.text);
            ImGui::TableNextColumn();
            RightAligned(FormatTime(ranked ? ranked->ms : -1), ranked && ranked->ms >= 0 ? t.accent : t.dim);
            ImGui::TableNextColumn();
            RightAligned(CountText(boss.wins), t.dim);
        }
        ImGui::EndTable();
    }
    EndSideways(sideways);
    PopTable();
}

void LeaderboardPage::DrawTrophyCollection(trg::Ui& ui) {
    const float s = ui.scale();
    ui.Spacer(4);
    Title(ui, "Trophy Collection");
    const std::optional<LocalTrophies>& trophies = local_->trophies;
    if (!trophies || trophies->total <= 0) {
        Dim(ui, Tr("The trophy list is not available: see the Trophies page."));
    } else {
        ImGui::PushFont(ui.fonts().semibold, 0.0f);
        ImGui::Text(Tr("%d / %d unlocked     %d%%"), trophies->unlocked, trophies->total, trophies->percent);
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ui.theme().accent);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ui.theme().frame);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f * s);
        ImGui::ProgressBar(float(trophies->unlocked) / float(trophies->total), ImVec2(-FLT_MIN, 7.0f * s), "");
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        const float cup = std::round(16.0f * s);
        for (int i = 0; i < 4; ++i) {
            if (i) ImGui::SameLine(0.0f, 14.0f * s);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            DrawGradeCup(ImVec2(at.x, at.y + 2.0f * s), cup, i + 1);
            ImGui::Dummy(ImVec2(cup, cup));
            ImGui::SameLine(0.0f, 4.0f * s);
            ImGui::Text("%d / %d", trophies->earned[i], trophies->totals[i]);
        }
    }
}

void LeaderboardPage::DrawMyRecords(trg::Ui& ui, double now) {
    if (!local_) {
        DrawLoading(ui, "Loading...");
        return;
    }
    std::optional<MyRecords> mine;
    if (access_ == Access::kReady && participating_) {
        const std::string np = NpCommId();
        net::Json body = net::Json::Object();
        if (!np.empty()) body.set("np", np);
        const std::string key = "me|" + np;
        Want(key, "leaderboards.me", body);
        const AnswerCache::Entry* entry = cache_->Find(key);
        if (entry && entry->body) mine = ParseMyRecords(*entry->body);
        else if (entry && !entry->loading && !entry->error.empty()) DrawAnswerState(ui, key, entry, now);
        else DrawLoading(ui, "Loading...");
    }
    if (mine) DrawProfile(ui, *mine);
    DrawLocal(ui, mine ? &*mine : nullptr);
    DrawMyCombat(ui, mine ? &*mine : nullptr);
    DrawTrophyCollection(ui);
}

void LeaderboardPage::DrawMyCombat(trg::Ui& ui, const MyRecords* mine) {
    if (!ImGui::CollapsingHeader(Tr("Combat Statistics"))) return;
    const bool competitive = mine && ServerVersion() >= 5;
    std::vector<const CombatCharacter*> characters;
    const auto add = [&](const std::vector<CombatCharacter>& list) {
        for (const CombatCharacter& c : list)
            if (std::none_of(characters.begin(), characters.end(), [&](const CombatCharacter* k) { return k->id == c.id; }))
                characters.push_back(&c);
    };
    add(local_->combat);
    if (competitive) add(mine->combat);
    if (characters.empty()) {
        Dim(ui, Tr("No combat statistics available."));
        return;
    }
    const auto find = [&](const std::vector<CombatCharacter>& list) -> const CombatCharacter* {
        for (const CombatCharacter& c : list)
            if (c.id == combat_character_) return &c;
        return nullptr;
    };
    if (std::none_of(characters.begin(), characters.end(), [&](const CombatCharacter* c) { return c->id == combat_character_; }))
        combat_character_ = characters.front()->id;
    const auto name = [](const CombatCharacter& c) {
        return (c.name.empty() ? std::string(Tr(ClassLabel(c.klass))) : c.name) + " (" + Tr(ClassLabel(c.klass)) + ")";
    };
    const CombatCharacter* selected = find(local_->combat);
    if (!selected && competitive) selected = find(mine->combat);
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, 320.0f * ui.scale()));
    if (ImGui::BeginCombo("##combat-character", name(*selected).c_str())) {
        for (const CombatCharacter* c : characters)
            if (trg::Selectable(name(*c).c_str(), c->id == combat_character_)) combat_character_ = c->id;
        ImGui::EndCombo();
    }
    const CombatCharacter* local = find(local_->combat);
    if (local) {
        ImGui::SameLine();
        ImGui::PushFont(ui.fonts().semibold, 0.0f);
        const float badge_line = ImGui::GetTextLineHeight();
        ImGui::PopFont();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::floor((ImGui::GetFrameHeight() - badge_line) * 0.5f));
        DrawIntegrityBadge(ui, local->integrity, false);
        if (local->unknown && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tr(local->unknown));
    }
    const CombatCharacter* ranked = competitive ? find(mine->combat) : nullptr;
    const auto& theme = ui.theme();
    PushTable(theme);
    const bool sideways = BeginSideways("##combat-records_wide", 440.0f);
    if (ImGui::BeginTable("##combat-records", 3, kTableFlags)) {
        const auto value = [](const CombatCharacter* c, combat::Metric metric) -> std::optional<int64_t> {
            return c ? combat::At(c->totals, metric) : std::nullopt;
        };
        float width = std::max(ImGui::CalcTextSize(Tr("Local")).x, ImGui::CalcTextSize(Tr("Competitive")).x);
        for (const combat::Metric metric : combat::kMetrics)
            for (const CombatCharacter* c : {local, ranked})
                if (const auto v = value(c, metric)) width = std::max(width, ImGui::CalcTextSize(CountText(*v).c_str()).x);
        ImGui::TableSetupColumn(Tr("Statistic"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(Tr("Local"), ImGuiTableColumnFlags_WidthFixed, width + 8.0f * ui.scale());
        ImGui::TableSetupColumn(Tr("Competitive"), ImGuiTableColumnFlags_WidthFixed, width + 8.0f * ui.scale());
        ImGui::TableHeadersRow();
        for (const combat::Metric metric : combat::kMetrics) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Tr(combat::MetricLabel(metric)));
            for (const CombatCharacter* c : {local, ranked}) {
                ImGui::TableNextColumn();
                const auto v = value(c, metric);
                RightAligned(v ? CountText(*v) : "--", v ? theme.accent : theme.dim);
            }
        }
        ImGui::EndTable();
    }
    EndSideways(sideways);
    PopTable();
    Dim(ui, Tr("Local: every stage this PC played, whatever the character's integrity. Competitive: what this character "
               "did while it and the session were clean, published to the Leaderboards. Healing Done is not tracked."));
    if (!competitive) Dim(ui, Tr("Competitive combat records are unavailable."));
}

} // namespace dcp
