// SPDX-License-Identifier: GPL-2.0-or-later
// The Options menu (F1, or L3 + R3): the dcp.ini settings it offers, how each applies and where it saves. Settings the
// launcher alone owns have no row.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

#include <SDL3/SDL_scancode.h>

#include "advanced_camera_settings.h"
#include "dcp_comms.h"
#include "dcp_controller_labels.h"
#include "dcp_graphics.h"
#include "dcp_keys.h"
#include "dcp_menu_input.h"
#include "dcp_renderer.h"
#include "dcp_settings.h"
#include "dcp_voice.h"
#include "localization/ui_text.h"

namespace DcpOptions {

inline constexpr int kKey = SDL_SCANCODE_F1;
inline constexpr char kTitle[] = "OPTIONS";

// A Controls page line: the saved key (empty where there is no keyboard) and the controller chord (empty when off).
inline std::string HotkeyLine(const std::string& key, const std::string& chord) {
    if (key.empty() || chord.empty()) {
        return key.empty() ? chord : key;
    }
    return key + "  /  " + chord;
}

// The Controls page's Exit Game line: the saved key, and the controller chord while that shortcut is on. Read only.
inline std::string ExitGameHotkeyText(const std::string& key, bool controller_shortcut,
                                      DcpControllerLabels::Family family) {
    return HotkeyLine(key, controller_shortcut ? DcpControllerLabels::Shortcut(family, "L1 + R1 + Options") : "");
}

inline std::string CommsWheelHotkeyText(const std::string& key, int controller_shortcut,
                                        DcpControllerLabels::Family family) {
    if (controller_shortcut == dcp::comms::kControllerShortcutOff) {
        return key;
    }
    return HotkeyLine(key, DcpControllerLabels::Shortcut(family, dcp::comms::ControllerShortcutAt(controller_shortcut).label));
}

inline std::string OptionsMenuHotkeyText(const std::string& key, DcpControllerLabels::Family family) {
    return HotkeyLine(key, DcpControllerLabels::Shortcut(family, "L3 + R3"));
}

// A button's name as the overlays print it: the PlayStation words are translated, the letters and L1/LB are not.
inline std::string ButtonText(DcpControllerLabels::Family family, DcpControllerLabels::Button button) {
    return dcp::Tr(DcpControllerLabels::Name(family, button));
}

// The menu's navigation line; the keyboard keys follow the controller buttons where there is a keyboard.
inline std::string FooterHints(DcpControllerLabels::Family family, bool keyboard) {
    using DcpControllerLabels::Button;
    const std::string left = "\xE2\x80\xB9", right = "\xE2\x80\xBA";
    const auto keys = [keyboard](const char* text) { return keyboard ? std::string(" / ") + text : std::string(); };
    return std::string(dcp::Tr(keyboard ? "D-pad / Arrows  Select" : "D-pad  Select")) + "     " + left + " " + right +
           " / " + ButtonText(family, Button::kSouth) + "  " + dcp::Tr("Change") + "     [" +
           ButtonText(family, Button::kL1) + "] [" + ButtonText(family, Button::kR1) + "]" + keys("Q E") + "  " +
           dcp::Tr("Page") + "     " + ButtonText(family, Button::kEast) + keys("Esc") + "  " + dcp::Tr("Back");
}

// A dialog hint whose translated format names the confirm button, then the cancel button.
inline std::string ConfirmCancelHint(const char* format, DcpControllerLabels::Family family) {
    using DcpControllerLabels::Button;
    const std::string ok = ButtonText(family, Button::kSouth), cancel = ButtonText(family, Button::kEast);
    char text[256];
    std::snprintf(text, sizeof(text), dcp::Tr(format), ok.c_str(), cancel.c_str());
    return text;
}

// The translated format with one argument: the confirm button, then Enter where there is a keyboard.
inline std::string ConfirmHint(const char* format, DcpControllerLabels::Family family, bool keyboard) {
    std::string ok = ButtonText(family, DcpControllerLabels::Button::kSouth);
    char text[256];
    if (keyboard) {
        std::snprintf(text, sizeof(text), dcp::Tr("%s or Enter"), ok.c_str());
        ok = text;
    }
    std::snprintf(text, sizeof(text), dcp::Tr(format), ok.c_str());
    return text;
}

enum class Page { Display, Graphics, Gameplay, Trophies, Online, Controls, Cheats };
inline constexpr std::array kPages{Page::Display, Page::Graphics, Page::Gameplay, Page::Trophies,
                                   Page::Online,  Page::Controls, Page::Cheats};

struct PageList {
    std::array<Page, kPages.size()> pages{};
    size_t count = 0;
};

// The pages on offer: Online Play replaces the Cheats page, which is locked then, with the Online page.
constexpr PageList VisiblePages(bool online_play) {
    PageList list;
    for (const Page page : kPages) {
        if (page == (online_play ? Page::Cheats : Page::Online)) {
            continue;
        }
        list.pages[list.count++] = page;
    }
    return list;
}

constexpr int PageIndex(const PageList& list, Page page) {
    for (size_t i = 0; i < list.count; ++i) {
        if (list.pages[i] == page) {
            return int(i);
        }
    }
    return -1;
}

// The index of the selected page, or of Controls when that page is no longer on offer.
constexpr int RecoverPage(const PageList& list, Page selected) {
    const int index = PageIndex(list, selected);
    return index >= 0 ? index : std::max(PageIndex(list, Page::Controls), 0);
}

constexpr const char* PageName(Page page) {
    switch (page) {
    case Page::Display: return "Display";
    case Page::Graphics: return "Graphics";
    case Page::Gameplay: return "Gameplay";
    case Page::Trophies: return "Trophies";
    case Page::Online: return "Online";
    case Page::Controls: return "Controls";
    case Page::Cheats: return "Cheats";
    }
    return "";
}

constexpr const char* PageNote(Page page) {
    switch (page) {
    case Page::Display:
#ifdef __ANDROID__
        return "The Vulkan driver is chosen automatically: Turnip on supported Adreno GPUs, otherwise the system driver.";
#else
        return "Window size, Monitor and Graphics card are launcher-only: change them before pressing Play.";
#endif
    case Page::Graphics:
        return "Renderer, render resolution and texture filtering apply after a restart.";
    case Page::Gameplay:
        return "Language and Arachnophobia Safe Mode are launcher-only.";
    case Page::Trophies:
        return "Changes apply at once. The Trophy Key and the trophy list are on the launcher's Trophies page.";
    case Page::Online:
        return "Online name, friends and friend requests are managed in the launcher.";
    case Page::Controls:
        return "Keyboard bindings, port hotkeys and controller prompts are launcher-only.";
    case Page::Cheats:
        return "Session only: nothing here is saved to the launcher.";
    }
    return "";
}

inline constexpr int kDefaultWindowHeight = 1080;

inline constexpr char kRestartNote[] = "Some changes apply after a restart.";

// Live: the game reads it every frame. Restart: saved now, read once at the start.
enum class Apply { Live, Restart };

struct Choice {
    std::string_view value;
    std::string_view label;
};

inline constexpr Choice kOffOn[] = {{"0", "Off"}, {"1", "On"}};
inline constexpr Choice kPointerModes[] = {{"hold", "Hold"}, {"always_on", "Always On"}};
inline constexpr Choice kVoiceLanguages[] = {{"default", "Game Default"}, {"english", "English"}, {"japanese", "Japanese"}};
inline constexpr Choice kHiddenShown[] = {{"0", "Hidden"}, {"1", "Shown"}};
inline constexpr Choice kRenderers[] = {
    {"auto", "Auto (Recommended)"},
    {"vulkan13", "Vulkan 1.3"},
    {"vulkan12", "Vulkan 1.2 (Experimental)"},
    {"vulkan11", "Vulkan 1.1 (Experimental)"},
#ifndef __ANDROID__
    {"opengl", "OpenGL (Experimental)"},
#endif
#ifdef _WIN32
    {"d3d11", "Direct3D 11 (Experimental)"},
#endif
};
#ifdef _WIN32
inline constexpr char kRendererHelp[] =
    "Auto picks the best renderer and Vulkan version. Vulkan 1.3 is the standard renderer; Vulkan 1.2 and 1.1 are "
    "experimental modes for older cards and drivers, can be slower and need specific hardware features. OpenGL and "
    "Direct3D 11 are experimental and render only part of the game.";
#else
inline constexpr char kRendererHelp[] =
    "Auto picks the best renderer and Vulkan version. Vulkan 1.3 is the standard renderer; Vulkan 1.2 and 1.1 are "
    "experimental modes for older cards and drivers, can be slower and need specific hardware features. OpenGL is "
    "experimental and renders only part of the game.";
#endif
inline constexpr Choice kRenderResolutions[] = {{"native", "Native (1080p)"}, {"480p", "480p"},   {"720p", "720p"},
                                                {"1440p", "1440p"},           {"1800p", "1800p"}, {"4K", "4K"}};
inline constexpr Choice kAspectRatios[] = {{"auto", "Automatic (Match Display)"},
                                           {"16:9", "16:9 Original"},
                                           {"16:10", "16:10"},
                                           {"21:9", "21:9 Ultrawide"},
                                           {"32:9", "32:9 Super Ultrawide"},
                                           {"4:3", "4:3"},
                                           {"5:4", "5:4"}};
inline constexpr char kTrueAspectRatioHelp[] =
    "Keeps the game's proportions and shows more of the stage above and below. Screens with a fixed picture stay "
    "16:9 with black bars. Off squeezes the 16:9 picture into the shape. Available with 16:10, 4:3 and 5:4.";
inline constexpr Choice kCameraModes[] = {
    {"original", "Original (Default)"}, {"stable", "Stable"}, {"follow_player", "Follow Player"}};
inline constexpr Choice kCameraZooms[] = {{"dynamic", "Dynamic (Default)"}, {"50", "50%"},   {"75", "75%"},
                                          {"85", "85%"},                    {"100", "100%"}, {"125", "125%"}};
inline constexpr char kCameraModeHelp[] =
    "Original keeps the game's camera. Stable smooths small camera movements and zoom changes. Follow Player keeps "
    "the camera on your character, also online; with several players on this PC the screen stays shared. Scripted "
    "scenes keep their own camera.";
inline constexpr char kCameraZoomHelp[] =
    "Dynamic keeps the game's automatic zoom. A percentage fixes the world's size against the game's single-player "
    "view: lower values show more of the stage, higher values show characters larger. Small rooms and the stage's edges can hold "
    "the view closer. The HUD does not change.";
inline constexpr Choice kUpscaling[] = {{"0", "Off"}, {"1", "FSR 1"}};
inline constexpr Choice kAntiAliasing[] = {{"0", "Off"}, {"1", "SMAA"}};
inline constexpr Choice kDisplayModes[] = {{"windowed", "Windowed"}, {"borderless", "Borderless Fullscreen"}};
inline constexpr Choice kPresentations[] = {{"letterbox", "Letterbox"}, {"stretch", "Stretch"}};
inline constexpr Choice kAnisotropy[] = {{"0", "Game"}, {"2", "2x"}, {"4", "4x"}, {"8", "8x"}, {"16", "16x"}};
inline constexpr Choice kFrameRates[] = {{"30", "30 FPS"},   {"60", "60 FPS (Original)"}, {"90", "90 FPS"},
                                         {"120", "120 FPS"}, {"144", "144 FPS"},         {"165", "165 FPS"},
                                         {"240", "240 FPS"}, {"0", "Unlimited"}};
inline constexpr Choice kStrengths[] = {
    {"0", "0%"},   {"5", "5%"},   {"10", "10%"}, {"15", "15%"}, {"20", "20%"}, {"25", "25%"}, {"30", "30%"},
    {"35", "35%"}, {"40", "40%"}, {"45", "45%"}, {"50", "50%"}, {"55", "55%"}, {"60", "60%"}, {"65", "65%"},
    {"70", "70%"}, {"75", "75%"}, {"80", "80%"}, {"85", "85%"}, {"90", "90%"}, {"95", "95%"}, {"100", "100%"}};

inline constexpr Choice kTrophyPositions[] = {{"top_right", "Top Right"},       {"top_left", "Top Left"},
                                              {"top_center", "Top Center"},     {"bottom_right", "Bottom Right"},
                                              {"bottom_left", "Bottom Left"},   {"bottom_center", "Bottom Center"}};
inline constexpr Choice kTrophyDurations[] = {{"3", "3 s"}, {"4", "4 s"}, {"5", "5 s"}, {"6", "6 s"},
                                              {"7", "7 s"}, {"8", "8 s"}, {"9", "9 s"}, {"10", "10 s"}};
inline constexpr Choice kTrophySizes[] = {{"75", "75%"}, {"100", "100%"}, {"125", "125%"}, {"150", "150%"}};

// The Trophies page's Test Trophy Notification row: one grade, or all four in a row ending with Platinum.
inline constexpr Choice kTrophyTests[] = {{"bronze", "Bronze"}, {"silver", "Silver"}, {"gold", "Gold"},
                                          {"platinum", "Platinum"}, {"all", "All Four"}};

inline constexpr Choice kMouseSensitivities[] = {{"25", "25%"}, {"30", "30%"}, {"35", "35%"}, {"40", "40%"}, {"45", "45%"}, {"50", "50%"}, {"55", "55%"}, {"60", "60%"}, {"65", "65%"}, {"70", "70%"}, {"75", "75%"}, {"80", "80%"}, {"85", "85%"}, {"90", "90%"}, {"95", "95%"}, {"100", "100%"}, {"105", "105%"}, {"110", "110%"}, {"115", "115%"}, {"120", "120%"}, {"125", "125%"}, {"130", "130%"}, {"135", "135%"}, {"140", "140%"}, {"145", "145%"}, {"150", "150%"}, {"155", "155%"}, {"160", "160%"}, {"165", "165%"}, {"170", "170%"}, {"175", "175%"}, {"180", "180%"}, {"185", "185%"}, {"190", "190%"}, {"195", "195%"}, {"200", "200%"}};

enum class Id {
    DisplayMode,
    VSync,
    AspectRatio,
    TrueUltrawide,
    TrueAspectRatio,
    CameraMode,
    CameraZoom,
    Renderer,
    RenderResolution,
    Presentation,
    Upscaling,
    Sharpening,
    SharpeningStrength,
    AntiAliasing,
    TextureFiltering,
    SkipIntro,
    VoiceLanguage,
    JapaneseMenuButtons,
    ControllerRumble,
    NintendoControls,
    MouseControls,
    MousePointerMode,
    MouseSensitivity,
    FrameRate,
    FrameRateInTitle,
    ResolutionInTitle,
    FrameCounter,
    StorySkipOffer,
    TutorialSkipOffer,
    UnlockGallery,
    EnableBossBattle,
    UnlockLabyrinth,
    UnlockUltimateTower,
    AiCompanionCooking,
    StopCookingTimer,
    TrophyNotifications,
    TrophyPosition,
    TrophyDuration,
    TrophySize,
    TrophySound,
    TrophyVolume,
};

struct Setting {
    Id id;
    Page page;
    const char* key; ///< the dcp.ini line the launcher writes
    const char* label;
    const char* help;
    Apply apply;
    std::span<const Choice> choices;
    unsigned feature = 0; ///< DcpSettings::Feature the game build must support; 0: every build
};

inline constexpr Setting kSettings[] = {
    {Id::DisplayMode, Page::Display, "display_mode", "Display mode",
     "Borderless Fullscreen fills the monitor. F11 also switches it.", Apply::Live, kDisplayModes},
    {Id::VSync, Page::Display, "vsync", "VSync",
     "On prevents tearing. Off allows it, for the lowest latency and G-Sync/FreeSync.", Apply::Live, kOffOn},
    {Id::AspectRatio, Page::Display, "aspect_ratio", "Aspect Ratio",
     "The shape the game renders in. The saved window width follows it.", Apply::Restart,
     kAspectRatios, DcpSettings::RenderResolution},
    {Id::TrueUltrawide, Page::Display, "true_ultrawide", "True Ultrawide",
     "Experimental. Expands gameplay beyond 16:9. Some scenes may show unintended background elements. Available with "
     "21:9 and 32:9.",
     Apply::Restart, kOffOn, DcpSettings::TrueUltrawide},
    {Id::TrueAspectRatio, Page::Display, "true_aspect_ratio", "True Aspect Ratio", kTrueAspectRatioHelp, Apply::Restart,
     kOffOn, DcpSettings::TrueUltrawide},
    {Id::CameraMode, Page::Display, ADVANCED_CAMERA_MODE_KEY, "Camera Mode", kCameraModeHelp, Apply::Live, kCameraModes,
     DcpSettings::AdvancedCamera},
    {Id::CameraZoom, Page::Display, ADVANCED_CAMERA_ZOOM_KEY, "Camera Zoom", kCameraZoomHelp, Apply::Live, kCameraZooms,
     DcpSettings::AdvancedCamera},
    {Id::Renderer, Page::Graphics, "renderer", "Renderer",
     kRendererHelp,
     Apply::Restart, kRenderers},
    {Id::RenderResolution, Page::Graphics, "render_resolution", "Render resolution",
     "The resolution the game renders at. It is separate from the window size: the picture is scaled to the window. "
     "1440p and above need a powerful graphics card.",
     Apply::Restart, kRenderResolutions, DcpSettings::RenderResolution},
    {Id::Presentation, Page::Graphics, "presentation", "Presentation",
     "How the picture fits a window or display with a different aspect ratio.", Apply::Live, kPresentations},
    {Id::Upscaling, Page::Graphics, "fsr1", "Upscaling",
     "Enlarges the picture to a bigger window with AMD FidelityFX Super Resolution 1.", Apply::Live, kUpscaling},
    {Id::Sharpening, Page::Graphics, "rcas", "Sharpening",
     "Sharpens the final picture (AMD RCAS), alone or together with FSR 1 in a bigger window.", Apply::Live, kOffOn},
    {Id::SharpeningStrength, Page::Graphics, "rcas_strength", "Sharpening strength", "How strong the sharpening is.",
     Apply::Live, kStrengths},
    {Id::AntiAliasing, Page::Graphics, "smaa", "Anti-aliasing",
     "SMAA smooths jagged edges on the finished picture, at a small cost in speed.", Apply::Live, kAntiAliasing},
    {Id::TextureFiltering, Page::Graphics, "anisotropy", "Texture filtering",
     "Sharper textures seen at an angle. Game uses the game's own filtering.", Apply::Restart, kAnisotropy},
    {Id::SkipIntro, Page::Gameplay, "skip_intro", "Skip Intro",
     "Skips startup logos and the opening movie, then starts at the title screen.", Apply::Restart, kOffOn},
    {Id::VoiceLanguage, Page::Gameplay, "voice_language", "Voice Language",
     "The language of every spoken voice: characters, NPCs, enemies and the narrator. Each keeps its own voice. Menu & "
     "Subtitles do not change.",
     Apply::Restart, kVoiceLanguages, DcpSettings::VoiceLanguage},
    {Id::JapaneseMenuButtons, Page::Controls, "japanese_menu_buttons", "Japanese Menu Buttons",
     "Swaps Confirm and Cancel in the menus, as in the Japanese release. Combat controls do not change.", Apply::Restart, kOffOn},
    {Id::ControllerRumble, Page::Controls, "controller_rumble", "Controller Rumble",
     "Off disables controller vibration.", Apply::Live, kOffOn},
    {Id::NintendoControls, Page::Controls, "nintendo_controls", "Nintendo Controls",
     "Swaps Cross with Circle and Square with Triangle on every controller. Menu buttons and button pictures are separate settings.",
     Apply::Live, kOffOn},
    {Id::MouseControls, Page::Controls, "mouse_controls", "Mouse Controls",
     "Enables mouse buttons, wheel and pointer controls during gameplay.", Apply::Live, kOffOn},
    {Id::MousePointerMode, Page::Controls, "mouse_pointer_mode", "Pointer Control Mode",
     "Hold moves the game's pointer while the Pointer Control button is held. Always On moves it whenever the mouse is "
     "free for gameplay, which suits a trackpad.",
     Apply::Live, kPointerModes},
    {Id::MouseSensitivity, Page::Controls, "mouse_pointer_sensitivity", "Mouse Sensitivity",
     "Controls how fast mouse movement moves the game's pointer.", Apply::Live, kMouseSensitivities},
    {Id::FrameRate, Page::Gameplay, "frame_rate", "Frame rate",
     "60 FPS is the original game rate. 120 and faster draw extra frames between the game's own on supported game "
     "builds; game speed and animation timing do not change. 90 shows the last frame again.",
     Apply::Restart, kFrameRates},
    {Id::FrameRateInTitle, Page::Gameplay, "show_fps_title", "Frame rate in title",
     "Shows the frame rate in the window title.", Apply::Live, kOffOn},
    {Id::ResolutionInTitle, Page::Gameplay, "show_resolution_title", "Render resolution in title",
     "Shows the game's render resolution in the window title.", Apply::Live, kOffOn},
    {Id::FrameCounter, Page::Gameplay, "show_fps", "Frame counter",
     "Shows the frame rate and frame time in a corner of the game. F2 also switches it for this session.",
     Apply::Live, kHiddenShown},
    {Id::StorySkipOffer, Page::Gameplay, "story_skip_offer", "Story Skip Offer",
     "Offers the game's built-in story skip when creating a new character.", Apply::Restart, kOffOn},
    {Id::TutorialSkipOffer, Page::Gameplay, "tutorial_skip_offer", "Tutorial Skip Offer",
     "Lets new characters choose whether to begin the tutorial.", Apply::Restart, kOffOn},
    {Id::UnlockGallery, Page::Gameplay, "unlock_gallery", "Unlock Gallery",
     "Unlocks all Gallery content while enabled without changing save progress.", Apply::Restart, kOffOn,
     DcpSettings::UnlockGallery},
    {Id::EnableBossBattle, Page::Gameplay, "enable_boss_battle", "Enable Boss Battle",
     "Adds Boss Battle to the Dragon's Haven Inn menu, after Report adventurers. Applies the next time the Inn menu "
     "opens. Fights there never change campaign progress. Online, only the host needs this option.",
     Apply::Live, kOffOn, DcpSettings::BossBattle},
    {Id::UnlockLabyrinth, Page::Gameplay, "unlock_labyrinth", "Unlock Labyrinth of Chaos",
     "Opens the Labyrinth of Chaos as soon as the Stables are available. Floors, rewards and progress stay the game's own.",
     Apply::Restart, kOffOn},
    {Id::UnlockUltimateTower, Page::Gameplay, "unlock_ultimate_tower", "Unlock Ultimate + Tower of Mirages",
     "Lets the Temple change the difficulty to Ultimate as soon as the Stables are available. On Ultimate, the Stables "
     "lead to the Tower of Mirages. Nothing is marked as cleared. A character on Ultimate stays on it when this is "
     "turned Off: change back to Normal at the Temple first.",
     Apply::Restart, kOffOn},
    {Id::AiCompanionCooking, Page::Gameplay, "ai_companion_cooking", "AI Companion Cooking",
     "Allow AI-controlled companions to prepare and serve food during cooking camps.", Apply::Live, kOffOn, DcpSettings::AiCompanionCooking},
    {Id::StopCookingTimer, Page::Gameplay, "stop_cooking_timer", "Stop Cooking Timer",
     "Stops the cooking countdown, allowing you to cook at your own pace. Turn it off to resume the countdown.", Apply::Live,
     kOffOn, DcpSettings::StopCookingTimer},
    {Id::TrophyNotifications, Page::Trophies, "trophy_notifications", "Trophy Notifications",
     "Shows a notification with the trophy's icon, name and grade when you earn one.", Apply::Live, kOffOn},
    {Id::TrophyPosition, Page::Trophies, "trophy_notification_position", "Notification Position",
     "The corner or edge of the screen where trophy notifications appear.", Apply::Live, kTrophyPositions},
    {Id::TrophyDuration, Page::Trophies, "trophy_notification_duration", "Notification Duration",
     "How long each trophy notification stays on screen, including its animation.", Apply::Live, kTrophyDurations},
    {Id::TrophySize, Page::Trophies, "trophy_notification_size", "Notification Size", "The size of trophy notifications.",
     Apply::Live, kTrophySizes},
    {Id::TrophySound, Page::Trophies, "trophy_notification_sound", "Notification Sound",
     "Plays a short chime when a trophy notification appears.", Apply::Live, kOffOn},
    {Id::TrophyVolume, Page::Trophies, "trophy_notification_volume", "Notification Volume",
     "The chime's volume, separate from the game's own volume.", Apply::Live, kStrengths},
};

constexpr const Setting& SettingOf(Id id) {
    return kSettings[size_t(id)];
}

constexpr bool SettingsInOrder() {
    for (size_t i = 0; i < std::size(kSettings); ++i) {
        if (size_t(kSettings[i].id) != i) {
            return false;
        }
    }
    return true;
}
static_assert(SettingsInOrder());

inline int ChoiceIndex(const Setting& setting, std::string_view value) {
    for (size_t i = 0; i < setting.choices.size(); ++i) {
        if (setting.choices[i].value == value) {
            return int(i);
        }
    }
    return -1;
}

inline std::string Current(const DcpSettings::Values& v, Id id) {
    const auto flag = [](bool on) { return std::string(on ? "1" : "0"); };
    switch (id) {
    case Id::DisplayMode:
        return std::string(DcpGraphics::DisplayModeKeys[size_t(std::clamp(v.display_mode.load(), 0,
                                                                          int(DcpGraphics::DisplayModeCount) - 1))]);
    case Id::VSync: return flag(v.vsync);
    case Id::AspectRatio:
        return v.aspect_ratio == DcpGraphics::AutoAspectRatioKey ? std::string(DcpGraphics::AutoAspectRatioKey)
                                                                : std::string(DcpGraphics::ParseAspectRatio(v.aspect_ratio).key);
    case Id::TrueUltrawide: return flag(v.true_ultrawide);
    case Id::TrueAspectRatio: return flag(v.true_aspect_ratio);
    case Id::CameraMode: return advanced_camera_mode_key(v.camera_mode.load());
    case Id::CameraZoom: return advanced_camera_zoom_key(v.camera_zoom.load());
    case Id::Renderer:
        return std::string(DcpRenderer::ChoiceKeys[size_t(std::clamp(v.renderer.load(), 0, int(DcpRenderer::ChoiceCount) - 1))]);
    case Id::RenderResolution: return std::string(DcpGraphics::ParseRenderResolution(v.render_resolution));
    case Id::Presentation:
        return std::string(DcpGraphics::PresentationKeys[size_t(std::clamp(v.presentation.load(), 0,
                                                                           int(DcpGraphics::PresentationCount) - 1))]);
    case Id::Upscaling: return flag(v.fsr1);
    case Id::Sharpening: return flag(v.rcas);
    case Id::SharpeningStrength: return std::to_string(v.rcas_strength.load());
    case Id::AntiAliasing: return flag(v.smaa);
    case Id::TextureFiltering: return std::to_string(v.anisotropy.load());
    case Id::SkipIntro: return flag(v.skip_intro);
    case Id::VoiceLanguage:
        return dcp_voice_language_key(dcp_voice_language_resolve(v.voice_language, v.legacy_japanese_npc_voices));
    case Id::JapaneseMenuButtons: return flag(v.japanese_menu_buttons);
    case Id::ControllerRumble: return flag(v.controller_rumble);
    case Id::NintendoControls: return flag(v.nintendo_controls);
    case Id::MouseControls: return flag(v.mouse_controls);
    case Id::MousePointerMode: return std::string(dcp_pointer_mode_name(v.mouse_pointer_mode.load()));
    case Id::MouseSensitivity: return std::to_string(v.mouse_sensitivity.load());
    case Id::FrameRate: return std::to_string(v.frame_rate.load());
    case Id::FrameRateInTitle: return flag(v.show_fps_title);
    case Id::ResolutionInTitle: return flag(v.show_resolution_title);
    case Id::FrameCounter: return flag(v.show_fps);
    case Id::StorySkipOffer: return flag(v.story_skip_offer);
    case Id::TutorialSkipOffer: return flag(v.tutorial_skip_offer);
    case Id::UnlockGallery: return flag(v.unlock_gallery);
    case Id::EnableBossBattle: return flag(v.enable_boss_battle);
    case Id::UnlockLabyrinth: return flag(v.unlock_labyrinth);
    case Id::UnlockUltimateTower: return flag(v.unlock_ultimate_tower);
    case Id::AiCompanionCooking: return flag(v.ai_companion_cooking);
    case Id::StopCookingTimer: return flag(v.stop_cooking_timer);
    case Id::TrophyNotifications: return flag(v.trophy_notifications);
    case Id::TrophyPosition:
        return std::string(dcp::trophies::notice::PositionKey(dcp::trophies::notice::Position(v.trophy_position.load())));
    case Id::TrophyDuration: return std::to_string(v.trophy_duration.load());
    case Id::TrophySize: return std::to_string(v.trophy_size.load());
    case Id::TrophySound: return flag(v.trophy_sound);
    case Id::TrophyVolume: return std::to_string(v.trophy_volume.load());
    }
    return {};
}

// Rows whose backend the platform does not have. Android: no window modes or title bar and no mouse input route.
constexpr bool OnPlatform(Id id) {
#ifdef __ANDROID__
    switch (id) {
    case Id::DisplayMode:
    case Id::FrameRateInTitle:
    case Id::ResolutionInTitle:
    case Id::MouseControls:
    case Id::MousePointerMode:
    case Id::MouseSensitivity: return false;
    default: return true;
    }
#else
    (void)id;
    return true;
#endif
}

// Whether the platform and the running game build support the setting; the menu shows no row for one they do not.
inline bool Available(const Setting& setting, const DcpSettings::Values& v) {
    return OnPlatform(setting.id) && (setting.feature == 0 || (v.features.load() & setting.feature) != 0);
}

// True Ultrawide and True Aspect Ratio are the same choice for wider and narrower shapes: one row, the chosen shape's;
// 16:9 offers neither. `aspect_ratio` names a shape; Automatic is resolved first (ResolvedShape).
inline bool FitsShape(Id id, std::string_view aspect_ratio) {
    const DcpGraphics::AspectRatio& aspect = DcpGraphics::ParseAspectRatio(aspect_ratio);
    if (id == Id::TrueAspectRatio) return DcpGraphics::NarrowerThanOriginal(aspect);
    if (id == Id::TrueUltrawide) return DcpGraphics::WiderThanOriginal(aspect);
    return true;
}

// The shape a Shown or saved aspect_ratio selects on the display the game is on.
inline std::string_view ResolvedShape(std::string_view aspect_ratio, const DcpSettings::Values& v) {
    return DcpGraphics::ResolveAspectRatio(aspect_ratio, v.display_width, v.display_height).key;
}

// What the video core and the window read each frame. Only called for Live settings.
inline void ApplyLive(DcpSettings::Values& v, Id id, std::string_view value) {
    const bool on = value == "1";
    switch (id) {
    case Id::DisplayMode: v.display_mode = DcpGraphics::ParseDisplayMode(value); break;
    case Id::VSync: v.vsync = on; break;
    case Id::Presentation: v.presentation = DcpGraphics::ParsePresentation(value); break;
    case Id::Upscaling: v.fsr1 = on; break;
    case Id::Sharpening: v.rcas = on; break;
    case Id::SharpeningStrength: v.rcas_strength = DcpGraphics::ParseRcasStrength(std::atoi(std::string(value).c_str())); break;
    case Id::AntiAliasing: v.smaa = on; break;
    case Id::FrameRateInTitle: v.show_fps_title = on; break;
    case Id::ResolutionInTitle: v.show_resolution_title = on; break;
    case Id::FrameCounter: v.show_fps = on; break;
    case Id::ControllerRumble: v.controller_rumble = on; break;
    case Id::NintendoControls: v.nintendo_controls = on; break;
    case Id::MouseControls: v.mouse_controls = on; break;
    case Id::MousePointerMode: v.mouse_pointer_mode = std::max(dcp_pointer_mode_from_name(std::string(value).c_str()), 0); break;
    case Id::MouseSensitivity: v.mouse_sensitivity = dcp_pointer_sensitivity_normalize(std::atoi(std::string(value).c_str())); break;
    case Id::EnableBossBattle: v.enable_boss_battle = on; break;
    case Id::AiCompanionCooking: v.ai_companion_cooking = on; break;
    case Id::StopCookingTimer: v.stop_cooking_timer = on; break;
    case Id::CameraMode:
        v.camera_mode = advanced_camera_mode_or_default(advanced_camera_mode_from_key(std::string(value).c_str()));
        break;
    case Id::CameraZoom:
        v.camera_zoom = advanced_camera_zoom_or_default(advanced_camera_zoom_from_key(std::string(value).c_str()));
        break;
    case Id::TrophyNotifications:
    case Id::TrophyPosition:
    case Id::TrophyDuration:
    case Id::TrophySize:
    case Id::TrophySound:
    case Id::TrophyVolume: {
        dcp::trophies::notice::Settings notice = DcpSettings::TrophyNotice(v);
        dcp::trophies::notice::ApplySetting(notice, SettingOf(id).key, value);
        DcpSettings::StoreTrophyNotice(v, notice);
        break;
    }
    case Id::AspectRatio:
    case Id::TrueUltrawide:
    case Id::TrueAspectRatio:
    case Id::Renderer:
    case Id::RenderResolution:
    case Id::TextureFiltering:
    case Id::SkipIntro:
    case Id::VoiceLanguage:
    case Id::JapaneseMenuButtons:
    case Id::FrameRate:
    case Id::StorySkipOffer:
    case Id::TutorialSkipOffer:
    case Id::UnlockGallery:
    case Id::UnlockLabyrinth:
    case Id::UnlockUltimateTower: break;
    }
}

struct Outcome {
    bool changed = false;
    bool saved = true;
};

// The menu's settings over the running session: a Live choice changes the values the game reads and a Restart choice
// waits in pending_, shown as chosen but not applied. Both save to dcp.ini at once.
class Options {
public:
    explicit Options(DcpSettings::Values& values) : values_(values) {}

    std::string Shown(Id id) const {
        const std::string& pending = pending_[size_t(id)];
        return pending.empty() ? Current(values_, id) : pending;
    }

    bool Pending(Id id) const { return !pending_[size_t(id)].empty(); }

    bool RestartPending() const {
        for (const std::string& pending : pending_) {
            if (!pending.empty()) {
                return true;
            }
        }
        return false;
    }

    Outcome Choose(Id id, std::string_view value) {
        const Setting& setting = SettingOf(id);
        if (ChoiceIndex(setting, value) < 0 || Shown(id) == value) {
            return {};
        }
        if (setting.apply == Apply::Live) {
            ApplyLive(values_, id, value);
        } else {
            pending_[size_t(id)] = value == Current(values_, id) ? std::string() : std::string(value);
        }
        return {true, DcpSettings::SaveEntries(EntriesFor(setting, value))};
    }

    Outcome Step(Id id, int step) {
        const Setting& setting = SettingOf(id);
        const int next = dcp::menu::StepChoice(ChoiceIndex(setting, Shown(id)), int(setting.choices.size()), step);
        return next < 0 ? Outcome{} : Choose(id, setting.choices[size_t(next)].value);
    }

    Outcome Cycle(Id id) {
        const Setting& setting = SettingOf(id);
        const int next = dcp::menu::NextChoiceWrapping(ChoiceIndex(setting, Shown(id)), int(setting.choices.size()));
        return next < 0 ? Outcome{} : Choose(id, setting.choices[size_t(next)].value);
    }

private:
    // An aspect ratio also saves the window width that keeps the window the same height, as the launcher does.
    DcpSettings::Entries EntriesFor(const Setting& setting, std::string_view value) const {
        DcpSettings::Entries entries{{setting.key, std::string(value)}};
        if (setting.id == Id::AspectRatio) {
            const int height = values_.requested_height > 0 ? values_.requested_height.load() : kDefaultWindowHeight;
            entries.emplace_back(
                "window_width",
                std::to_string(DcpGraphics::WindowWidthFor(
                    height, DcpGraphics::ResolveAspectRatio(value, values_.display_width, values_.display_height))));
        }
        return entries;
    }

    DcpSettings::Values& values_;
    std::array<std::string, std::size(kSettings)> pending_;
};

} // namespace DcpOptions
