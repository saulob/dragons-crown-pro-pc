#include "mobile_dialog.h"

#include <algorithm>
#include <cfloat>
#include <iterator>
#include <utility>

#include <imgui.h>

#ifdef __ANDROID__
#include "host.h"
#endif
#include "localization/ui_text.h"

namespace dcp {
namespace {

constexpr float kTouchDp = 48.0f;
constexpr float kFallbackTouchHeight = 56.0f;

void DrawChoiceIcon(ImDrawList* draw, ChoiceIcon icon, ImVec2 origin, float size, ImU32 color, ImU32 cut) {
    const float x0 = origin.x, y0 = origin.y, x1 = origin.x + size, y1 = origin.y + size;
    if (icon == ChoiceIcon::kFile) {
        const float left = x0 + size * 0.16f, right = x1 - size * 0.16f, fold = size * 0.28f;
        const ImVec2 outline[] = {{left, y0}, {right - fold, y0}, {right, y0 + fold}, {right, y1}, {left, y1}};
        draw->AddConvexPolyFilled(outline, static_cast<int>(std::size(outline)), color);
        draw->AddTriangleFilled({right - fold, y0}, {right, y0 + fold}, {right - fold, y0 + fold}, cut);
        for (const float row : {0.52f, 0.7f}) {
            draw->AddRectFilled({left + size * 0.14f, y0 + size * row}, {right - size * 0.14f, y0 + size * (row + 0.07f)}, cut);
        }
    } else if (icon == ChoiceIcon::kFolder) {
        const float top = y0 + size * 0.2f;
        draw->AddRectFilled({x0, y0 + size * 0.06f}, {x0 + size * 0.42f, top + size * 0.1f}, color, size * 0.06f);
        draw->AddRectFilled({x0, top}, {x1, y1 - size * 0.06f}, color, size * 0.08f);
    }
}

bool ChoiceButton(const char* label, ChoiceIcon icon, float height, float icon_size, ImU32 on_accent, ImU32 accent) {
    const bool clicked = ImGui::Button(label, ImVec2(ImGui::GetContentRegionAvail().x, height));
    if (icon != ChoiceIcon::kNone) {
        const ImVec2 min = ImGui::GetItemRectMin();
        DrawChoiceIcon(ImGui::GetWindowDrawList(), icon, ImVec2(min.x + icon_size * 0.7f, min.y + (height - icon_size) * 0.5f),
                       icon_size, on_accent, accent);
    }
    return clicked;
}

} // namespace

float TouchHeight(float dp, float density, float framebuffer_scale) {
    if (density <= 0.0f || framebuffer_scale <= 0.0f) return kFallbackTouchHeight;
    return std::max(kFallbackTouchHeight * 0.75f, dp * density / framebuffer_scale);
}

MobileDialogStyle MobileDialogStyleFor(const trg::Theme& theme, const trg::Fonts& fonts, float scale) {
    float density = 0.0f;
#ifdef __ANDROID__
    density = AndroidDisplayDensity();
#endif
    return {&theme, &fonts, scale, TouchHeight(kTouchDp, density, ImGui::GetIO().DisplayFramebufferScale.x)};
}

std::optional<int> MobileChoiceDialog(const char* id, bool open, const char* title, const char* text,
                                      std::span<const MobileChoice> choices, const MobileDialogStyle& style) {
    if (open) ImGui::OpenPopup(id);
    const trg::Theme& theme = *style.theme;
    const float body = ImGui::GetFontSize();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float margin = body * 0.75f;
    const float width = std::min(viewport->Size.x - 2.0f * margin, body * 30.0f);
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, std::max(1.0f, viewport->Size.y - 2.0f * margin)));
    const std::pair<ImGuiCol, ImVec4> colors[] = {
        {ImGuiCol_PopupBg, theme.popup}, {ImGuiCol_Border, theme.border_panel}, {ImGuiCol_Text, theme.text},
        {ImGuiCol_ModalWindowDimBg, ImVec4(0.0f, 0.0f, 0.0f, 0.72f)}};
    for (const auto& [slot, color] : colors) ImGui::PushStyleColor(slot, color);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(body * 1.2f, body * 1.1f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, body * 0.6f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, body * 0.4f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(body * 0.6f, body * 0.7f));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings;
    std::optional<int> result;
    if (ImGui::BeginPopupModal(id, nullptr, kFlags)) {
        ImGui::PushFont(style.fonts->bold, body * 1.4f);
        ImGui::TextWrapped("%s", title);
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, theme.dim);
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0.0f, body * 0.2f));
        const float height = std::max(style.touch_height, ImGui::GetFrameHeight());
        const std::pair<ImGuiCol, ImVec4> accent[] = {{ImGuiCol_Button, theme.accent},
                                                      {ImGuiCol_ButtonHovered, theme.accent_hot},
                                                      {ImGuiCol_ButtonActive, theme.accent},
                                                      {ImGuiCol_Text, theme.on_accent}};
        for (const auto& [slot, color] : accent) ImGui::PushStyleColor(slot, color);
        for (size_t i = 0; i < choices.size(); ++i) {
            if (ChoiceButton(choices[i].label, choices[i].icon, height, height * 0.46f, ImGui::GetColorU32(theme.on_accent),
                             ImGui::GetColorU32(theme.accent))) {
                result = static_cast<int>(i);
            }
            if (i == 0) ImGui::SetItemDefaultFocus();
        }
        ImGui::PopStyleColor(static_cast<int>(std::size(accent)));
        ImGui::Dummy(ImVec2(0.0f, body * 0.3f));
        if (ImGui::Button(Tr("Cancel"), ImVec2(ImGui::GetContentRegionAvail().x, height))) result = kDialogCancelled;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) result = kDialogCancelled;
        if (result) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(5);
    ImGui::PopStyleColor(static_cast<int>(std::size(colors)));
    return result;
}

} // namespace dcp
