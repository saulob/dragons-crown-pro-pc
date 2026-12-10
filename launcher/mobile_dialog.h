#pragma once

#include <optional>
#include <span>

#include <trg/launcher.h>

namespace dcp {

#ifdef __ANDROID__
inline constexpr bool kMobileDialogs = true;
#else
inline constexpr bool kMobileDialogs = false;
#endif

enum class ChoiceIcon { kNone, kFile, kFolder };

struct MobileChoice {
    const char* label;
    ChoiceIcon icon;
};

struct MobileDialogStyle {
    const trg::Theme* theme;
    const trg::Fonts* fonts;
    float scale;        // trg::Ui::scale()
    float touch_height; // the smallest button height, in ImGui units
};

inline constexpr int kDialogCancelled = -1;

// The height of `dp` density-independent pixels in ImGui units; a fixed fallback when the density is unknown.
float TouchHeight(float dp, float density, float framebuffer_scale);

MobileDialogStyle MobileDialogStyleFor(const trg::Theme& theme, const trg::Fonts& fonts, float scale);

// A centered modal over a darkened launcher: a title, a short text, one full-width button per choice and a Cancel
// button. Returns the chosen index or kDialogCancelled (Cancel, Escape, Android Back) once, and nullopt otherwise.
// The popup is closed before it returns.
std::optional<int> MobileChoiceDialog(const char* id, bool open, const char* title, const char* text,
                                      std::span<const MobileChoice> choices, const MobileDialogStyle& style);

} // namespace dcp
