#include "online_lists.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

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

void DrawFriendRows(trg::Ui& ui, const std::vector<OnlinePlayer>& outgoing, const std::vector<OnlinePlayer>& friends,
                    const FriendActions& actions) {
    if (outgoing.empty() && friends.empty()) return;
    float width = 0.0f;
    if (!outgoing.empty()) width = ButtonWidth(Tr("Cancel request"));
    if (!friends.empty()) width = std::max(width, ButtonWidth(Tr("Remove")));
    ui.FitControls(width);
    for (const OnlinePlayer& r : outgoing) {
        ui.Row(r.name.c_str(), "Your request is waiting for an answer.");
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

void DrawLobbyRows(trg::Ui& ui, const std::vector<LobbyPlayer>& players, const LobbyRowActions& actions) {
    float width = 0.0f;
    for (const LobbyPlayer& player : players) width = std::max(width, LobbyActionWidth(player));
    ui.FitControls(width);
    for (const LobbyPlayer& player : players) {
        const LobbyAction action = LobbyActionOf(player.relation);
        ui.RowLeft(player.name.c_str());
        ImGui::PushFont(nullptr, trg::layout::kTextHelp);
        std::string client = Tr(LobbyVersionLabel(player));
        if (const std::string platform = LobbyPlatformLabel(player); !platform.empty()) client += " \xC2\xB7 " + Tr(platform);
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
