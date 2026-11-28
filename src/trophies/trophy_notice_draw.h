// Draws a trophy notification card with Dear ImGui. The game overlay and the launcher preview both use it, each with
// its own font and textures.
#pragma once

#include <cfloat>
#include <string>
#include <vector>

#include "imgui.h"
#include "trophies/trophy_notice.h"

namespace dcp::trophies::notice {

struct Metal {
    ImU32 bright, base, dark;
};

inline Metal MetalOf(Grade grade) {
    switch (grade) {
    case Grade::kPlatinum: return {IM_COL32(214, 240, 255, 255), IM_COL32(150, 210, 240, 255), IM_COL32(44, 70, 92, 255)};
    case Grade::kGold: return {IM_COL32(255, 226, 140, 255), IM_COL32(222, 176, 64, 255), IM_COL32(92, 64, 18, 255)};
    case Grade::kSilver: return {IM_COL32(240, 243, 250, 255), IM_COL32(186, 192, 206, 255), IM_COL32(62, 66, 78, 255)};
    case Grade::kBronze: return {IM_COL32(240, 178, 120, 255), IM_COL32(196, 124, 64, 255), IM_COL32(84, 46, 20, 255)};
    case Grade::kUnknown: break;
    }
    return {IM_COL32(220, 214, 200, 255), IM_COL32(170, 160, 142, 255), IM_COL32(64, 56, 46, 255)};
}

inline ImU32 Fade(ImU32 color, float alpha) {
    const float a = float((color >> IM_COL32_A_SHIFT) & 0xFF) * Clamp01(alpha);
    return (color & ~IM_COL32_A_MASK) | (ImU32(a + 0.5f) << IM_COL32_A_SHIFT);
}

inline void DrawCup(ImDrawList* dl, ImVec2 c, float s, ImU32 color) {
    constexpr float kPi = 3.14159265358979f;
    dl->PathLineTo(ImVec2(c.x - 0.30f * s, c.y - 0.40f * s));
    dl->PathLineTo(ImVec2(c.x + 0.30f * s, c.y - 0.40f * s));
    dl->PathArcTo(ImVec2(c.x, c.y - 0.12f * s), 0.30f * s, 0.0f, kPi, 14);
    dl->PathFillConvex(color);
    dl->PathArcTo(ImVec2(c.x - 0.30f * s, c.y - 0.22f * s), 0.11f * s, kPi * 0.5f, kPi * 1.5f, 10);
    dl->PathStroke(color, 0, 0.06f * s);
    dl->PathArcTo(ImVec2(c.x + 0.30f * s, c.y - 0.22f * s), 0.11f * s, -kPi * 0.5f, kPi * 0.5f, 10);
    dl->PathStroke(color, 0, 0.06f * s);
    dl->AddRectFilled(ImVec2(c.x - 0.05f * s, c.y + 0.14f * s), ImVec2(c.x + 0.05f * s, c.y + 0.31f * s), color);
    dl->AddRectFilled(ImVec2(c.x - 0.21f * s, c.y + 0.30f * s), ImVec2(c.x + 0.21f * s, c.y + 0.40f * s), color, 0.03f * s);
}

struct Card {
    Layout layout;
    Grade grade = Grade::kUnknown;
    std::string label, name, grade_label;
};

inline float TextWidth(ImFont* font, float px, const std::string& text) {
    return font->CalcTextSizeA(px, FLT_MAX, 0.0f, text.c_str()).x;
}

// `earned` and `grade_label` arrive translated; `grade_label` is empty for a trophy whose grade is unknown.
inline Card PrepareCard(ImFont* font, const Rect& area, const Settings& settings, const Notice& notice, std::string earned,
                        std::string grade_label, const std::vector<Rect>& avoid = {}) {
    Card card;
    card.grade = notice.grade;
    card.label = std::move(earned);
    card.grade_label = std::move(grade_label);
    const std::string name = DrawableName(notice, [font](char32_t cp) { return cp > 0xFFFF || font->IsGlyphInFont(ImWchar(cp)); });
    const float grade_width = card.grade_label.empty() ? 0.0f : TextWidth(font, 15.0f, card.grade_label) + 20.0f;
    const float widest = std::max({TextWidth(font, 15.0f, card.label), TextWidth(font, 22.0f, name), grade_width});
    card.layout = ComputeLayout(area, settings.size_percent, settings.position, widest, avoid);
    const Layout& l = card.layout;
    card.name = FitText(name, l.text_right - l.text_x, [&](const std::string& text) { return TextWidth(font, l.name_px, text); });
    return card;
}

inline void DrawCard(ImDrawList* dl, ImFont* font, const Card& card, const Frame& frame, const ImTextureRef* icon) {
    const float a = frame.visibility;
    if (a <= 0.002f) {
        return;
    }
    const Layout& l = card.layout;
    const float u = l.unit, r = l.rounding;
    const ImVec2 off(l.slide_x * (1.0f - a), l.slide_y * (1.0f - a));
    const ImVec2 p0(l.card.x0 + off.x, l.card.y0 + off.y), p1(l.card.x1 + off.x, l.card.y1 + off.y);
    const Metal metal = MetalOf(card.grade);
    const bool platinum = card.grade == Grade::kPlatinum;

    dl->AddRectFilled(ImVec2(p0.x, p0.y + 4 * u), ImVec2(p1.x, p1.y + 6 * u), Fade(IM_COL32(0, 0, 0, 255), 0.32f * a), r);
    if (frame.glow > 0.0f) {
        const float spread = platinum ? 1.5f : 1.0f;
        for (int k = 1; k <= 4; ++k) {
            const float grow = float(k) * 2.5f * u * spread;
            dl->AddRect(ImVec2(p0.x - grow, p0.y - grow), ImVec2(p1.x + grow, p1.y + grow),
                        Fade(metal.bright, 0.22f * frame.glow * a / float(k)), r + grow, 0, 2.0f * u);
        }
    }
    dl->AddRectFilled(p0, p1, Fade(IM_COL32(22, 15, 10, 255), 0.90f * a), r);
    dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + (p1.y - p0.y) * 0.42f), Fade(IM_COL32(255, 236, 200, 255), 0.045f * a), r,
                      ImDrawFlags_RoundCornersTop);
    dl->AddRectFilled(p0, ImVec2(p0.x + 4 * u, p1.y), Fade(metal.base, a), r, ImDrawFlags_RoundCornersLeft);
    dl->AddRect(p0, p1, Fade(metal.base, 0.85f * a), r, 0, 1.5f * u);
    dl->AddRect(ImVec2(p0.x + 3 * u, p0.y + 3 * u), ImVec2(p1.x - 3 * u, p1.y - 3 * u), Fade(metal.dark, 0.7f * a),
                r - 3 * u, 0, 1.0f * u);
    if (platinum) {
        dl->AddRect(ImVec2(p0.x - 2 * u, p0.y - 2 * u), ImVec2(p1.x + 2 * u, p1.y + 2 * u), Fade(metal.bright, 0.35f * a),
                    r + 2 * u, 0, 1.0f * u);
    }
    if (frame.sheen >= 0.0f) {
        constexpr float kPi = 3.14159265358979f;
        const float h = p1.y - p0.y, band = 22.0f * u;
        const float x = p0.x - h + (p1.x - p0.x + h + band) * frame.sheen;
        const float strength = (platinum ? 0.16f : 0.10f) * std::sin(kPi * frame.sheen) * a;
        dl->PushClipRect(p0, p1, true);
        dl->AddQuadFilled(ImVec2(x, p1.y), ImVec2(x + h * 0.6f, p0.y), ImVec2(x + h * 0.6f + band, p0.y),
                          ImVec2(x + band, p1.y), Fade(IM_COL32(255, 255, 255, 255), strength));
        dl->PopClipRect();
    }

    const ImVec2 i0(l.icon.x0 + off.x, l.icon.y0 + off.y), i1(l.icon.x1 + off.x, l.icon.y1 + off.y);
    const float frame_px = 2.0f * u;
    dl->AddRectFilled(ImVec2(i0.x - frame_px, i0.y - frame_px), ImVec2(i1.x + frame_px, i1.y + frame_px),
                      Fade(metal.dark, a), 7 * u);
    if (icon) {
        dl->AddImageRounded(*icon, i0, i1, ImVec2(0, 0), ImVec2(1, 1), Fade(IM_COL32_WHITE, a), 6 * u);
    } else {
        dl->AddRectFilled(i0, i1, Fade(IM_COL32(40, 28, 18, 255), a), 6 * u);
        DrawCup(dl, ImVec2((i0.x + i1.x) * 0.5f, (i0.y + i1.y) * 0.5f), (i1.y - i0.y) * 0.62f, Fade(metal.base, a));
    }
    dl->AddRect(ImVec2(i0.x - frame_px, i0.y - frame_px), ImVec2(i1.x + frame_px, i1.y + frame_px),
                Fade(metal.base, 0.9f * a), 7 * u, 0, 1.5f * u);

    dl->AddText(font, l.label_px, ImVec2(l.text_x + off.x, l.label_y + off.y), Fade(IM_COL32(226, 204, 164, 255), a),
                card.label.c_str());
    dl->AddText(font, l.name_px, ImVec2(l.text_x + off.x, l.name_y + off.y), Fade(IM_COL32(250, 244, 230, 255), a),
                card.name.c_str());
    if (!card.grade_label.empty()) {
        const float g = l.grade_px;
        DrawCup(dl, ImVec2(l.text_x + off.x + g * 0.5f, l.grade_y + off.y + g * 0.55f), g, Fade(metal.base, a));
        dl->AddText(font, g, ImVec2(l.text_x + off.x + g * 1.25f, l.grade_y + off.y), Fade(metal.bright, a),
                    card.grade_label.c_str());
    }
}

} // namespace dcp::trophies::notice
