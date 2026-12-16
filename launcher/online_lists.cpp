#include "online_lists.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <utility>

#include <imgui.h>

#include "localization/ui_text.h"

namespace dcp {
namespace {

constexpr float kPi = 3.14159265f;

float ButtonWidth(const char* label) {
    return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

// Moves the cursor so that an item of `width` ends at the right edge of the column.
void AlignRight(float width) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - width));
}

bool RightButton(const char* label) {
    AlignRight(ButtonWidth(label));
    return ImGui::Button(label);
}

// A person with a plus, centred in the last item.
void DrawAddFriendIcon() {
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const ImVec2 c((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const float r = std::floor((max.y - min.y) * 0.24f);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddCircleFilled(ImVec2(c.x - r * 0.45f, c.y - r * 0.45f), r * 0.45f, ink);
    draw->PathArcTo(ImVec2(c.x - r * 0.45f, c.y + r * 0.9f), r * 0.8f, kPi, kPi * 2.0f);
    draw->PathFillConvex(ink);
    const float thickness = std::max(1.5f, r * 0.22f), arm = r * 0.45f;
    const ImVec2 plus(c.x + r * 0.85f, c.y - r * 0.15f);
    draw->AddLine(ImVec2(plus.x - arm, plus.y), ImVec2(plus.x + arm, plus.y), ink, thickness);
    draw->AddLine(ImVec2(plus.x, plus.y - arm), ImVec2(plus.x, plus.y + arm), ink, thickness);
}

// A circular arrow, centred in the last item.
void DrawRefreshIcon() {
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const ImVec2 c((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const float r = std::floor((max.y - min.y) * 0.22f);
    const float thickness = std::max(1.5f, r * 0.22f), end = kPi * 1.75f;
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PathArcTo(c, r, kPi * 0.15f, end);
    draw->PathStroke(ink, ImDrawFlags_None, thickness);
    const ImVec2 tip(c.x + std::cos(end) * r, c.y + std::sin(end) * r);
    const float head = r * 0.55f;
    draw->AddTriangleFilled(ImVec2(tip.x + head * 0.2f, tip.y + head), ImVec2(tip.x + head * 0.2f, tip.y - head * 0.6f),
                            ImVec2(tip.x - head * 1.1f, tip.y + head * 0.2f), ink);
}

std::function<ImTextureID(const FileIconAsset&, int)>& ClientIconSource() {
    static std::function<ImTextureID(const FileIconAsset&, int)> source;
    return source;
}

// The embedded icon when it can be drawn: a project's official artwork in its own colours, the neutral icon in the text
// colour. Otherwise a plain shape of the same size: a crown for OpenCrown, a pad for this project, a circle for the rest.
void DrawClientIcon(ImDrawList* draw, ImVec2 at, float size, ClientProject project, ImU32 ink) {
    const ClientProjectInfo& info = ClientProjectOf(project);
    const int pixels = int(size * std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f) + 0.5f);
    const ImTextureID texture =
        ClientIconSource() ? ClientIconSource()({info.icon, 0.9f, nullptr, info.artwork}, pixels) : ImTextureID{};
    if (texture != ImTextureID{}) {
        draw->AddImage(ImTextureRef(texture), at, ImVec2(at.x + size, at.y + size), ImVec2(0, 0), ImVec2(1, 1),
                       info.artwork ? IM_COL32_WHITE : ink);
        return;
    }
    const float t = std::max(1.0f, size * 0.1f);
    if (project == ClientProject::kOpenCrown) {
        const ImVec2 points[] = {{at.x + size * 0.1f, at.y + size * 0.8f}, {at.x + size * 0.1f, at.y + size * 0.3f},
                                 {at.x + size * 0.32f, at.y + size * 0.52f}, {at.x + size * 0.5f, at.y + size * 0.2f},
                                 {at.x + size * 0.68f, at.y + size * 0.52f}, {at.x + size * 0.9f, at.y + size * 0.3f},
                                 {at.x + size * 0.9f, at.y + size * 0.8f}};
        draw->AddPolyline(points, 7, ink, ImDrawFlags_Closed, t);
    } else if (project == ClientProject::kDragon) {
        draw->AddRect(ImVec2(at.x + size * 0.08f, at.y + size * 0.28f), ImVec2(at.x + size * 0.92f, at.y + size * 0.72f), ink,
                      size * 0.2f, ImDrawFlags_None, t);
    } else {
        draw->AddCircle(ImVec2(at.x + size * 0.5f, at.y + size * 0.5f), size * 0.4f, ink, 20, t);
    }
}

float ProjectIconSize() {
    return std::round(ImGui::GetTextLineHeight() * 0.95f);
}

// The icon at the cursor as tall as the current line of text, then the next item on the same line; it names the project
// on hover.
void ProjectIcon(trg::Ui& ui, ClientProject project) {
    const float line = ImGui::GetTextLineHeight();
    const float size = ProjectIconSize();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    DrawClientIcon(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + std::floor((line - size) * 0.5f)), size, project,
                   ImGui::GetColorU32(ui.theme().text));
    ImGui::Dummy(ImVec2(size, line));
    ImGui::SetItemTooltip("%s", Tr(ClientProjectOf(project).name));
    ImGui::SameLine(0.0f, std::round(6.0f * ui.scale()));
}

// A player's name with its project's icon before it, where the row's label goes.
void ClientName(trg::Ui& ui, const std::string& name, ClientProject project) {
    ui.RowLeft(nullptr);
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    ProjectIcon(ui, project);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, trg::layout::kLabelGap * ui.scale()));
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().text);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(name.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::PopFont();
}

std::string JoinParts(const std::vector<std::string>& parts) {
    std::string text;
    for (const std::string& part : parts) {
        if (!text.empty()) text += " \xC2\xB7 ";
        text += Tr(part);
    }
    return text;
}

ClientProject FilterProject(LobbyFilter option) {
    return option == LobbyFilter::kDragon ? ClientProject::kDragon : ClientProject::kOpenCrown;
}

// One button per project with its icon and count; true when the choice changed.
bool DrawLobbyFilter(trg::Ui& ui, const std::vector<LobbyPlayer>& players, LobbyFilter& filter) {
    bool changed = false;
    const float touch = trg::TouchHeight();
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    float x = 0.0f;
    const float width = ImGui::GetContentRegionAvail().x;
    for (const LobbyFilter option : kLobbyFilters) {
        const std::string label = std::string(Tr(LobbyFilterLabel(option))) + " (" +
                                  std::to_string(LobbyFilterCount(option, players)) + ")";
        const bool icon = option != LobbyFilter::kAll;
        const float lead = icon ? ProjectIconSize() + std::round(6.0f * ui.scale()) : 0.0f;
        const ImVec2 size(ButtonWidth(label.c_str()) + lead, touch > 0.0f ? touch : 0.0f);
        if (x > 0.0f && x + spacing + size.x <= width) {
            ImGui::SameLine();
            x += spacing;
        } else {
            x = 0.0f;
        }
        x += size.x;
        const bool chosen = option == filter;
        ImGui::PushID(static_cast<int>(option));
        if (icon) ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(1.0f, 0.5f));
        if (chosen ? ui.AccentButton(label.c_str(), size) : ImGui::Button(label.c_str(), size)) {
            changed = changed || !chosen;
            filter = option;
        }
        if (icon) {
            ImGui::PopStyleVar();
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            const float side = ProjectIconSize();
            DrawClientIcon(ImGui::GetWindowDrawList(),
                           ImVec2(min.x + ImGui::GetStyle().FramePadding.x, std::floor((min.y + max.y - side) * 0.5f)), side,
                           FilterProject(option), ImGui::GetColorU32(ImGuiCol_Text));
        }
        if (chosen) {
            // The chosen view is underlined as well as tinted, so it never depends on colour alone.
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            const float t = std::max(2.0f, std::round(2.0f * ui.scale()));
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(min.x + t * 2.0f, max.y - t * 2.0f), ImVec2(max.x - t * 2.0f, max.y - t),
                                                      ImGui::GetColorU32(ImGuiCol_Text));
        }
        ImGui::PopID();
    }
    ui.Spacer(4);
    return changed;
}

// The name, then the status line in the row's help style with "Incompatible" in the attention colour.
void FriendRow(trg::Ui& ui, const OnlinePlayer& player) {
    const FriendStatus status = FriendStatusOf(player);
    if (player.client_listed && player.online) ClientName(ui, player.name, player.project);
    else ui.RowLeft(player.name.c_str());
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    std::string status_text = status.text;
    const std::string presence = FriendPresence(player);
    if (status_text.rfind(presence, 0) == 0) {
        status_text.replace(0, presence.size(), Tr(presence));
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(status_text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    if (status.incompatible) {
        ImGui::TextColored(ui.theme().warn_dot, "%s", Tr("Incompatible"));
    }
    ImGui::PopFont();
    ui.RowControl();
}

float LobbyActionWidth(const LobbyPlayer& player) {
    const LobbyAction action = LobbyActionOf(player.relation);
    if (trg::TouchHeight() > 0.0f && player.relation == LobbyRelation::kNone) return trg::TouchHeight();
    float width = ButtonWidth(Tr(action.text));
    if (action.enabled && action.decline) width += ImGui::GetStyle().ItemSpacing.x + ButtonWidth(Tr("Decline"));
    return width;
}

} // namespace

void SetClientIconSource(std::function<ImTextureID(const FileIconAsset& icon, int pixels)> source) {
    ClientIconSource() = std::move(source);
}

void DrawProjectIcon(trg::Ui& ui, ClientProject project) {
    ProjectIcon(ui, project);
}

void DrawFriendRows(trg::Ui& ui, const std::vector<OnlinePlayer>& outgoing, const std::vector<OnlinePlayer>& friends,
                    const FriendActions& actions) {
    if (outgoing.empty() && friends.empty()) return;
    float width = 0.0f;
    if (!outgoing.empty()) width = ButtonWidth(Tr("Cancel request"));
    if (!friends.empty()) width = std::max(width, ButtonWidth(Tr("Remove")));
    ui.FitControls(width);
    for (const OnlinePlayer& r : outgoing) {
        if (r.client_listed) {
            ClientName(ui, r.name, r.project);
            ImGui::PushFont(nullptr, trg::layout::kTextHelp);
            ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(Tr("Your request is waiting for an answer."));
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ui.RowControl();
        } else {
            ui.Row(r.name.c_str(), "Your request is waiting for an answer.");
        }
        ImGui::PushID(("out" + r.account).c_str());
        if (RightButton(Tr("Cancel request"))) actions.cancel(r.account);
        ImGui::PopID();
    }
    for (const OnlinePlayer& f : friends) {
        FriendRow(ui, f);
        ImGui::PushID(("f" + f.account).c_str());
        if (RightButton(Tr("Remove"))) actions.remove(f.account);
        ImGui::PopID();
    }
    ui.FitControls(0.0f);
}

void DrawLobbyRows(trg::Ui& ui, const std::vector<LobbyPlayer>& players, const LobbyRowActions& actions,
                   LobbyFilter* filter) {
    const bool filtered = filter && LobbyListsClients(players);
    if (filtered) DrawLobbyFilter(ui, players, *filter);
    const LobbyFilter shown = filtered ? *filter : LobbyFilter::kAll;
    const bool listing = LobbyListsClients(players);
    float width = 0.0f;
    for (const LobbyPlayer& player : players) width = std::max(width, LobbyActionWidth(player));
    ui.FitControls(width);
    for (const LobbyPlayer& player : players) {
        if (!LobbyFilterMatches(shown, player)) continue;
        const LobbyAction action = LobbyActionOf(player.relation);
        if (player.client_listed || listing) ClientName(ui, player.name, player.project);
        else ui.RowLeft(player.name.c_str());
        ImGui::PushFont(nullptr, trg::layout::kTextHelp);
        const std::string client = JoinParts(LobbyClientParts(player));
        ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(client.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ui.RowControl();
        ImGui::PushID(player.player.c_str());
        if (!action.enabled) {
            ImGui::BeginDisabled();
            RightButton(Tr(action.text));
            ImGui::EndDisabled();
        } else if (action.decline) {
            AlignRight(LobbyActionWidth(player));
            if (ui.AccentButton(action.text, ImVec2(0, 0))) actions.add(player.player);
            ImGui::SameLine();
            if (ImGui::Button(Tr("Decline"))) actions.decline(player.player);
        } else if (const float side = trg::TouchHeight(); side > 0.0f) {
            AlignRight(side);
            if (ImGui::Button("##add_friend", ImVec2(side, side))) actions.add(player.player);
            ImGui::SetItemTooltip("%s", Tr(action.text));
            DrawAddFriendIcon();
        } else if (RightButton(Tr(action.text))) {
            actions.add(player.player);
        }
        ImGui::PopID();
    }
    ui.FitControls(0.0f);
}

bool DrawLobbyHeading(trg::Ui& ui, const LobbyHeading& heading) {
    const float touch = trg::TouchHeight();
    const ImGuiStyle& style = ImGui::GetStyle();
    const char* idle = Tr("Refresh lobby");
    const char* busy = Tr("Refreshing...");
    ui.Spacer(trg::layout::kSectionGap);

    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextSection);
    const ImVec2 title = ImGui::CalcTextSize(heading.title.c_str());
    ImGui::PopFont();
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    const ImVec2 updated = ImGui::CalcTextSize(heading.updated.c_str());
    ImGui::PopFont();
    const ImVec2 button(touch > 0.0f ? touch : std::max(ButtonWidth(idle), ButtonWidth(busy)),
                        touch > 0.0f ? touch : ImGui::GetFrameHeight());

    const float left = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x, top = ImGui::GetCursorPosY();
    const bool beside = title.x + style.ItemSpacing.x + button.x <= width;
    const float line = beside ? std::max(title.y, button.y) : title.y;
    ImGui::SetCursorPosY(top + std::floor((line - title.y) * 0.5f));
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextSection);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(heading.title.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopFont();

    // On a phone the time always has its own line; elsewhere it shares the title's while it fits.
    const bool inline_updated = beside && touch <= 0.0f && !heading.updated.empty() &&
                                title.x + updated.x + button.x + style.ItemSpacing.x * 2.0f <= width;
    const float button_x = left + std::max(0.0f, width - button.x);
    if (inline_updated) {
        ImGui::PushFont(nullptr, trg::layout::kTextHelp);
        ImGui::SetCursorPos(ImVec2(button_x - style.ItemSpacing.x - updated.x, top + std::floor((line - updated.y) * 0.5f)));
        ImGui::TextColored(ui.theme().dim, "%s", heading.updated.c_str());
        ImGui::PopFont();
    }
    if (beside) ImGui::SetCursorPos(ImVec2(button_x, top + std::floor((line - button.y) * 0.5f)));
    else ImGui::SetCursorPosX(button_x);
    ImGui::BeginDisabled(heading.refreshing || !heading.enabled);
    const char* label = heading.refreshing ? busy : idle;
    bool pressed = false;
    if (touch > 0.0f) {
        pressed = ImGui::Button("###refresh_lobby", button);
        ImGui::SetItemTooltip("%s", label);
        DrawRefreshIcon();
    } else {
        pressed = ImGui::Button((std::string(label) + "###refresh_lobby").c_str(), button);
    }
    ImGui::EndDisabled();
    if (beside) {
        ImGui::SetCursorPos(ImVec2(left, top + line));
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }
    if (!inline_updated && !heading.updated.empty()) ui.Help(heading.updated.c_str());
    return pressed;
}

} // namespace dcp
