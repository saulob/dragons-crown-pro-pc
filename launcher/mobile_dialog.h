#pragma once

#include <functional>
#include <optional>
#include <span>
#include <string>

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

struct MobileTopic {
    const char* title;
    std::string body;
    std::function<void()> content = nullptr; // drawn under the body while the topic is open
};

// Every modal below keeps its title and close button in place while its content scrolls, and closes on that button, a
// tap outside, Escape, gamepad B or Android Back.

// A centered modal over a darkened launcher: a title, a short text, one full-width button per choice and a dismiss
// button. Returns the chosen index or kDialogCancelled once, and nullopt otherwise. The popup is closed before it
// returns.
std::optional<int> MobileChoiceDialog(const char* id, bool open, const char* title, const char* text,
                                      std::span<const MobileChoice> choices, const MobileDialogStyle& style,
                                      const char* dismiss = "Cancel");

// The same modal listing collapsed topics, which touch, D-pad and keyboard walk and open one by one.
void MobileTopicDialog(const char* id, bool open, const char* title, std::span<const MobileTopic> topics,
                       const MobileDialogStyle& style, bool disabled = false);

// The same modal with any content: `content` gets the touch height and returns true to close it; `dismissed` runs when
// the close button, a tap outside, B or Back closed it instead.
void MobileContentDialog(const char* id, bool open, const char* title, const MobileDialogStyle& style,
                         const std::function<bool(float touch_height)>& content,
                         const std::function<void()>& dismissed = {});

// A round "i" drawn `glyph` units wide inside a button of `size` units; true when pressed.
bool InfoButton(const char* id, float size, float glyph, const trg::Theme& theme);

} // namespace dcp
