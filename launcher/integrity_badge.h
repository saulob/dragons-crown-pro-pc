// Character and shared-resource integrity as one badge on every page: a shield and the label in the tone's colour,
// then a short line.
#pragma once

#include <functional>
#include <optional>
#include <span>

#include <imgui.h>

#include "character_integrity.h"
#include "leaderboard_model.h"
#include "page_icons.h"

namespace trg {
class Ui;
struct Theme;
} // namespace trg

namespace dcp {

inline constexpr char kEditedCharacterPlayHelp[] =
    "You can keep playing with this character, including multiplayer where the server allows it.";

// Green when clean, red when it can never rank, a neutral grey when unknown; never the warning yellow.
ImVec4 IntegrityColor(const trg::Theme& theme, leaderboards::IntegrityTone tone);
void DrawShield(ImDrawList* draw, ImVec2 at, float size, ImU32 color);
// Where the ineligible mark (ineligible.svg) comes from; without it a drawn cross stands in.
void SetIntegrityIconSource(std::function<ImTextureID(const FileIconAsset& icon, int pixels)> source);
// The tone's mark in a square of `size` at `at`: the shield when clean or unknown, the ineligible mark otherwise.
void DrawIntegrityMark(ImDrawList* draw, ImVec2 at, float size, leaderboards::IntegrityTone tone, ImU32 color);
// On the current line; `detail` adds the short line after the label. `tooltip` is shown while the badge is hovered.
void DrawIntegrityBadge(trg::Ui& ui, std::optional<int> integrity, bool detail,
                        leaderboards::IntegrityScope scope = leaderboards::IntegrityScope::kCharacter,
                        const char* tooltip = nullptr);
// A green shield and a short safe line, for the pages where a change never marks a character.
void DrawSafeNote(trg::Ui& ui, const char* text, const char* tooltip = nullptr);
void DrawCompetitiveNote(trg::Ui& ui, const char* text, const char* tooltip = nullptr);
// The mark and label at `at`, on one line; `small` uses the help font. Returns the width it used.
float IntegrityInlineWidth(trg::Ui& ui, std::optional<int> integrity, bool small);
void DrawIntegrityInline(trg::Ui& ui, ImVec2 at, std::optional<int> integrity, bool small, const char* tooltip = nullptr);
class IntegrityFieldRow {
public:
    IntegrityFieldRow(trg::Ui& ui, const char* label, bool safe, const char* tooltip, const char* help = nullptr);
    void DrawHint() const;

private:
    trg::Ui& ui_;
    bool safe_;
    const char* tooltip_;
    ImVec2 label_end_;
};
// A settings row: the label on the left, the badge and its short line under it on the right.
void DrawIntegrityRow(trg::Ui& ui, const char* label, const char* help, std::optional<int> integrity,
                      leaderboards::IntegrityScope scope = leaderboards::IntegrityScope::kCharacter);
// "10 Clean · 1 Editor Used" on the current line, each count in its tone's colour; "--" without characters.
void DrawCharacterCounts(trg::Ui& ui, std::span<const int> integrities);
// A settings row with DrawCharacterCounts on the right, and under it why characters read as unknown.
void DrawCharacterIntegrityRow(trg::Ui& ui, const char* label, const char* help, std::span<const int> integrities,
                               std::span<const IntegrityUnknown> unknown = {});

} // namespace dcp
