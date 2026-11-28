#include "integrity_badge.h"

#include <algorithm>
#include <cmath>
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
void DrawIntegrityBadge(trg::Ui& ui, std::optional<int> integrity, bool detail) {
    const leaderboards::IntegrityInfo info = leaderboards::DescribeIntegrity(integrity);
    const ImVec4 color = IntegrityColor(ui.theme(), info.tone);
    const float s = ui.scale();
    ImGui::BeginGroup();
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    const float line = ImGui::GetTextLineHeight();
    const float mark = std::round(std::min(line, 16.0f * s));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    DrawIntegrityMark(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + std::floor((line - mark) * 0.5f)), mark, info.tone,
                      trg::Col(color));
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
}

void DrawIntegrityRow(trg::Ui& ui, const char* label, const char* help, std::optional<int> integrity) {
    ui.RowLeft(label, help);
    ui.RowControl();
    DrawIntegrityBadge(ui, integrity, false);
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
    ImGui::TextWrapped("%s", Tr(leaderboards::DescribeIntegrity(integrity).detail));
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

} // namespace dcp
