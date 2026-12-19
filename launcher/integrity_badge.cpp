#include "integrity_badge.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

#include "localization/ui_text.h"
#include "trg/launcher.h"
#include "trg/layout.h"

namespace dcp {
namespace {

std::function<ImTextureID(const FileIconAsset&, int)>& IconSource() {
    static std::function<ImTextureID(const FileIconAsset&, int)> source;
    return source;
}

constexpr ImVec4 kCompetitiveFieldColor(0.94f, 0.62f, 0.24f, 1.0f);

void DrawMarkOnLine(ImVec2 at, float line, float mark, leaderboards::IntegrityTone tone, ImVec4 color) {
    DrawIntegrityMark(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + (line - mark) * 0.5f), mark, tone,
                      trg::Col(color));
}

void DrawNote(trg::Ui& ui, const char* text, leaderboards::IntegrityTone tone, ImVec4 color, const char* tooltip) {
    const float s = ui.scale();
    ImGui::BeginGroup();
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    const float line = ImGui::GetTextLineHeight();
    const float mark = std::round(std::min(line, 13.0f * s));
    DrawMarkOnLine(ImGui::GetCursorScreenPos(), line, mark, tone, color);
    ImGui::Dummy(ImVec2(mark, line));
    ImGui::SameLine(0.0f, 4.0f * s);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", Tr(text));
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::EndGroup();
    if (tooltip && ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(Tr(tooltip));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

} // namespace

ImVec4 IntegrityColor(const trg::Theme& theme, leaderboards::IntegrityTone tone) {
    switch (tone) {
    case leaderboards::IntegrityTone::kClean: return theme.good_dot;
    case leaderboards::IntegrityTone::kIneligible: return ImVec4(0.93f, 0.33f, 0.31f, 1.0f);
    case leaderboards::IntegrityTone::kUnknown: break;
    }
    return ImVec4(0.62f, 0.64f, 0.68f, 1.0f);
}

void DrawShield(ImDrawList* draw, ImVec2 at, float size, ImU32 color) {
    const float w = size * 0.78f, x = at.x + (size - w) * 0.5f, y = at.y + size * 0.06f, h = size * 0.88f;
    const ImVec2 points[] = {{x, y + h * 0.16f}, {x + w * 0.5f, y}, {x + w, y + h * 0.16f},
                             {x + w, y + h * 0.48f}, {x + w * 0.5f, y + h}, {x, y + h * 0.48f}};
    draw->AddConvexPolyFilled(points, 6, color);
}

void SetIntegrityIconSource(std::function<ImTextureID(const FileIconAsset& icon, int pixels)> source) {
    IconSource() = std::move(source);
}

void DrawIntegrityMark(ImDrawList* draw, ImVec2 at, float size, leaderboards::IntegrityTone tone, ImU32 color) {
    if (tone != leaderboards::IntegrityTone::kIneligible) {
        DrawShield(draw, at, size, color);
        return;
    }
    const int pixels = int(size * std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f) + 0.5f);
    const ImTextureID texture = IconSource() ? IconSource()(kIneligibleIcon, pixels) : ImTextureID{};
    if (texture != ImTextureID{}) {
        draw->AddImage(ImTextureRef(texture), at, ImVec2(at.x + size, at.y + size), ImVec2(0, 0), ImVec2(1, 1), color);
        return;
    }
    const ImVec2 c(at.x + size * 0.5f, at.y + size * 0.5f);
    const float r = size * 0.42f, t = std::max(1.0f, size * 0.12f);
    draw->AddCircle(c, r, color, 20, t);
    draw->AddLine(ImVec2(c.x - r * 0.62f, c.y + r * 0.62f), ImVec2(c.x + r * 0.62f, c.y - r * 0.62f), color, t);
}

// The mark and the label share one line box, so both are centred on it at any font size.
void DrawIntegrityBadge(trg::Ui& ui, std::optional<int> integrity, bool detail, leaderboards::IntegrityScope scope,
                        const char* tooltip) {
    const leaderboards::IntegrityInfo info = leaderboards::DescribeIntegrity(integrity, scope);
    const ImVec4 color = IntegrityColor(ui.theme(), info.tone);
    const float s = ui.scale();
    ImGui::BeginGroup();
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    const float line = ImGui::GetTextLineHeight();
    const float mark = std::round(std::min(line, 16.0f * s));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    DrawMarkOnLine(at, line, mark, info.tone, color);
    ImGui::Dummy(ImVec2(mark, line));
    ImGui::SameLine(0.0f, 5.0f * s);
    ImGui::TextColored(color, "%s", Tr(info.label));
    ImGui::PopFont();
    if (detail) {
        ImGui::SameLine(0.0f, 8.0f * s);
        ImGui::PushFont(nullptr, trg::layout::kTextHelp);
        const float small = ImGui::GetTextLineHeight();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, std::floor((line - small) * 0.5f)));
        ImGui::TextColored(ui.theme().dim, "%s", Tr(info.detail));
        ImGui::PopFont();
    }
    ImGui::EndGroup();
    if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tr(tooltip));
}

float IntegrityInlineWidth(trg::Ui& ui, std::optional<int> integrity, bool small) {
    const leaderboards::IntegrityInfo info = leaderboards::DescribeIntegrity(integrity);
    const float s = ui.scale();
    if (small) ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    else ImGui::PushFont(ui.fonts().semibold, 0.0f);
    const float line = ImGui::GetTextLineHeight();
    const float mark = std::round(std::min(line, (small ? 13.0f : 16.0f) * s));
    const float width = mark + 4.0f * s + ImGui::CalcTextSize(Tr(info.label)).x;
    ImGui::PopFont();
    return width;
}

void DrawIntegrityInline(trg::Ui& ui, ImVec2 at, std::optional<int> integrity, bool small, const char* tooltip) {
    const leaderboards::IntegrityInfo info = leaderboards::DescribeIntegrity(integrity);
    const ImVec4 color = IntegrityColor(ui.theme(), info.tone);
    const float s = ui.scale();
    if (small) ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    else ImGui::PushFont(ui.fonts().semibold, 0.0f);
    const float line = ImGui::GetTextLineHeight();
    const float mark = std::round(std::min(line, (small ? 13.0f : 16.0f) * s));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    DrawMarkOnLine(at, line, mark, info.tone, color);
    const float text_x = at.x + mark + 4.0f * s;
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(text_x, at.y), trg::Col(color), Tr(info.label));
    const float text_w = ImGui::CalcTextSize(Tr(info.label)).x;
    ImGui::PopFont();
    if (tooltip) {
        const ImVec2 max(text_x + text_w, at.y + line);
        if (ImGui::IsMouseHoveringRect(at, max) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
            ImGui::SetTooltip("%s", Tr(tooltip));
        }
    }
}

void DrawSafeNote(trg::Ui& ui, const char* text, const char* tooltip) {
    DrawNote(ui, text, leaderboards::IntegrityTone::kClean, ui.theme().good_dot, tooltip);
}

void DrawCompetitiveNote(trg::Ui& ui, const char* text, const char* tooltip) {
    DrawNote(ui, text, leaderboards::IntegrityTone::kIneligible, ui.theme().warn_dot, tooltip);
}

IntegrityFieldRow::IntegrityFieldRow(trg::Ui& ui, const char* label, bool safe, const char* tooltip, const char* help)
    : ui_(ui), safe_(safe), tooltip_(tooltip) {
    ui.Row(Tr(label), help ? Tr(help) : nullptr);
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    const float label_w = ImGui::CalcTextSize(Tr(label)).x;
    const float label_line = ImGui::GetTextLineHeight();
    ImGui::PopFont();
    const ImVec2 item_min = ImGui::GetItemRectMin();
    const float top = help ? item_min.y - label_line - trg::layout::kLabelGap * ui.scale() : item_min.y;
    label_end_ = ImVec2(item_min.x + label_w, top + label_line * 0.5f);
}

void IntegrityFieldRow::DrawHint() const {
    const ImGuiTable* table = ImGui::GetCurrentTable();
    if (!table || table->CurrentColumn != 1) return;
    ImGuiWindow* window = table->InnerWindow;
    const float bottom = std::max(table->RowPosY2, window->DC.CursorMaxPos.y + table->RowCellPaddingY);
    ImRect row(table->WorkRect.Min.x, table->RowPosY1, table->WorkRect.Max.x, bottom);
    row.ClipWith(table->InnerClipRect);
    const bool hovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(row.Min, row.Max, false);
    const ImGuiContext& g = *GImGui;
    const ImRect nav = ImGui::WindowRectRelToAbs(window, window->NavRectRel[g.NavLayer]);
    const bool focused = g.NavWindow == window && g.NavId != 0 && g.NavCursorVisible &&
                         nav.Min.x >= table->Columns[1].MinX && row.Contains(nav.GetCenter());
    if (!hovered && !focused) return;

    const float s = ui_.scale();
    const char* text = Tr(safe_ ? "Safe to edit" : "Affects ranking eligibility");
    const ImVec4 color = safe_ ? ui_.theme().good_dot : kCompetitiveFieldColor;
    const auto tone = safe_ ? leaderboards::IntegrityTone::kClean : leaderboards::IntegrityTone::kIneligible;
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    const float text_line = ImGui::GetTextLineHeight();
    const float mark = std::round(std::min(text_line, 13.0f * s));
    const ImVec2 at(label_end_.x + 8.0f * s, label_end_.y - text_line * 0.5f);
    const float text_x = at.x + mark + 4.0f * s;
    const ImRect clip = table->Columns[0].ClipRect;
    if (at.x + mark <= clip.Max.x) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        // The control column is current, so use the label column's clip rectangle for the overlay.
        draw->PushClipRect(clip.Min, clip.Max);
        DrawMarkOnLine(at, text_line, mark, tone, color);
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::RenderTextEllipsis(draw, ImVec2(text_x, at.y), ImVec2(clip.Max.x, at.y + text_line),
                                  clip.Max.x, text, nullptr, nullptr);
        ImGui::PopStyleColor();
        draw->PopClipRect();
    }
    const ImVec2 help_min(clip.Min.x, at.y);
    const ImVec2 help_max(std::min(clip.Max.x, text_x + ImGui::CalcTextSize(text).x), at.y + text_line);
    if (hovered && tooltip_ && ImGui::IsMouseHoveringRect(help_min, help_max, false)) {
        ImGui::SetTooltip("%s", Tr(tooltip_));
    }
    ImGui::PopFont();
}

void DrawIntegrityRow(trg::Ui& ui, const char* label, const char* help, std::optional<int> integrity,
                      leaderboards::IntegrityScope scope) {
    ui.RowLeft(label, help);
    ui.RowControl();
    DrawIntegrityBadge(ui, integrity, false, scope);
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
    ImGui::TextWrapped("%s", Tr(leaderboards::DescribeIntegrity(integrity, scope).detail));
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void DrawCharacterCounts(trg::Ui& ui, std::span<const int> integrities) {
    const std::vector<leaderboards::IntegrityCount> counts = leaderboards::CountCharacterIntegrity(integrities);
    if (counts.empty()) {
        ImGui::TextColored(ui.theme().dim, "--");
        return;
    }
    const float s = ui.scale();
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    const float line = ImGui::GetTextLineHeight();
    const float mark = std::round(std::min(line, 14.0f * s));
    for (size_t i = 0; i < counts.size(); ++i) {
        const ImVec4 color = IntegrityColor(ui.theme(), counts[i].info.tone);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        DrawMarkOnLine(at, line, mark, counts[i].info.tone, color);
        ImGui::Dummy(ImVec2(mark, line));
        ImGui::SameLine(0.0f, 4.0f * s);
        const char* label = counts[i].info.count;
        if (counts[i].count == 1 && std::string_view(label) == "Clean Characters") label = "Clean Character";
        ImGui::TextColored(color, "%d %s", counts[i].count, Tr(label));
    }
    ImGui::PopFont();
}

void DrawCharacterIntegrityRow(trg::Ui& ui, const char* label, const char* help, std::span<const int> integrities,
                               std::span<const IntegrityUnknown> unknown) {
    ui.RowLeft(label, help);
    ui.RowControl();
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    DrawCharacterCounts(ui, integrities);
    ImGui::PopFont();
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
    for (const char* reason : IntegrityUnknownHelps(unknown)) ImGui::TextWrapped("%s", Tr(reason));
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

} // namespace dcp
