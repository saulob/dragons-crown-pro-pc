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
    const float launcher = trg::TouchHeight();
    return {&theme, &fonts, scale,
            launcher > 0.0f ? launcher : TouchHeight(kTouchDp, density, ImGui::GetIO().DisplayFramebufferScale.x)};
}

namespace {

// The launcher-wide look of a modal: `content` draws in the scrolling part and returns true to close it.
template <typename Content>
void Modal(const char* id, bool open, const char* title, const MobileDialogStyle& style, Content&& content,
           const std::function<void()>& dismissed = {}) {
    if (open) ImGui::OpenPopup(id);
    const trg::Theme& theme = *style.theme;
    const float body = ImGui::GetFontSize();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float margin = body * 0.75f;
    const float width = std::min(viewport->Size.x - 2.0f * margin, body * 30.0f);
    const float height_limit = std::max(1.0f, viewport->Size.y - 2.0f * margin);
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, height_limit));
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
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(id, nullptr, kFlags)) {
        const float height = std::max(style.touch_height, ImGui::GetFrameHeight());
        const bool close = trg::PopupCloseButton(height);
        const float top = ImGui::GetCursorPosY();
        ImGui::PushFont(style.fonts->bold, body * 1.25f);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - height);
        ImGui::TextUnformatted(title);
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        // The body starts below the close button.
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), top + height));
        const float body_limit = std::max(height, height_limit - ImGui::GetCursorPosY() - ImGui::GetStyle().WindowPadding.y);
        const float body_width = ImGui::GetContentRegionAvail().x;
        ImGui::SetNextWindowSizeConstraints(ImVec2(body_width, 0.0f), ImVec2(body_width, body_limit));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::BeginChild("##body", ImVec2(body_width, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        ImGui::PopStyleColor();
        const bool done = content(height);
        ImGui::EndChild();
        const bool dismiss = trg::PopupDismissed() || close;
        if (dismiss && !done && dismissed) dismissed();
        if (dismiss || done) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(5);
    ImGui::PopStyleColor(static_cast<int>(std::size(colors)));
}

} // namespace

std::optional<int> MobileChoiceDialog(const char* id, bool open, const char* title, const char* text,
                                      std::span<const MobileChoice> choices, const MobileDialogStyle& style,
                                      const char* dismiss) {
    const trg::Theme& theme = *style.theme;
    std::optional<int> result;
    Modal(id, open, title, style, [&](float height) {
        const float body = ImGui::GetFontSize();
        ImGui::PushStyleColor(ImGuiCol_Text, theme.dim);
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0.0f, body * 0.2f));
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
        if (ImGui::Button(Tr(dismiss), ImVec2(ImGui::GetContentRegionAvail().x, height))) result = kDialogCancelled;
        return result.has_value();
    }, [&] { result = kDialogCancelled; });
    return result;
}

void MobileTopicDialog(const char* id, bool open, const char* title, std::span<const MobileTopic> topics,
                       const MobileDialogStyle& style, bool disabled) {
    Modal(id, open, title, style, [&](float height) {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                            ImVec2(ImGui::GetStyle().FramePadding.x, (height - ImGui::GetFontSize()) * 0.5f));
        ImGui::BeginDisabled(disabled);
        for (size_t i = 0; i < topics.size(); ++i) {
            const bool expanded = ImGui::CollapsingHeader(Tr(topics[i].title));
            if (i == 0 && ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
            if (!expanded) continue;
            if (!topics[i].body.empty()) ImGui::TextWrapped("%s", topics[i].body.c_str());
            if (topics[i].content) {
                ImGui::PushID(static_cast<int>(i));
                topics[i].content();
                ImGui::PopID();
            }
        }
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        return false;
    });
}

void MobileContentDialog(const char* id, bool open, const char* title, const MobileDialogStyle& style,
                         const std::function<bool(float)>& content, const std::function<void()>& dismissed) {
    Modal(id, open, title, style, [&](float height) { return content(height); }, dismissed);
}

bool InfoButton(const char* id, float size, float glyph, const trg::Theme& theme) {
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size), ImGuiButtonFlags_EnableNav);
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 centre(min.x + size * 0.5f, min.y + size * 0.5f);
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 color = ImGui::GetColorU32(hot ? theme.accent_hot : theme.accent);
    const float line = std::max(1.0f, glyph * 0.09f);
    draw->AddCircle(centre, glyph * 0.5f, color, 0, line);
    draw->AddCircleFilled(ImVec2(centre.x, centre.y - glyph * 0.22f), glyph * 0.075f, color);
    draw->AddRectFilled(ImVec2(centre.x - glyph * 0.06f, centre.y - glyph * 0.07f),
                        ImVec2(centre.x + glyph * 0.06f, centre.y + glyph * 0.26f), color);
    return clicked;
}

} // namespace dcp
