// The launcher's view of user\dcp.ini, the file the video core reads at start.
// The video core reads it the same way (gpu/shim/dcp_settings.cpp); booleans are written as 1/0.
#pragma once

#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>

#include "advanced_camera_settings.h"
#include "dcp_cheats.h"
#include "game_profile.h"
#include "trg/settings.h"

struct DcpRunSettings;

namespace dcp {

inline constexpr char kShowLauncherKey[] = "show_launcher";
inline constexpr char kDisplayModeKey[] = "display_mode";
inline constexpr char kWindowWidthKey[] = "window_width";
inline constexpr char kWindowHeightKey[] = "window_height";
inline constexpr char kMonitorKey[] = "monitor";
inline constexpr char kVSyncKey[] = "vsync";
inline constexpr char kPresentationKey[] = "presentation";
inline constexpr char kUpscaleKey[] = "fsr1";
inline constexpr char kSharpenKey[] = "rcas";
inline constexpr char kSharpenStrengthKey[] = "rcas_strength";
inline constexpr char kRenderResolutionKey[] = "render_resolution";
inline constexpr char kNativeResolution[] = "native";
inline constexpr char kAspectRatioKey[] = "aspect_ratio";
inline constexpr char kDefaultAspectRatio[] = "16:9";
// Widens the scene's horizontal view (Hor+) for the aspect ratios wider than 16:9 (dcp_true_ultrawide_scale).
inline constexpr char kTrueUltrawideKey[] = "true_ultrawide";
// Extends the scene's vertical view (Vert+) for the aspect ratios narrower than 16:9 (dcp_true_aspect_growth).
inline constexpr char kTrueAspectRatioKey[] = "true_aspect_ratio";
// Advanced Camera (src/advanced_camera_settings.h): changed live by the Options menu too.
inline constexpr char kCameraModeKey[] = "camera_mode";
inline constexpr char kCameraZoomKey[] = "camera_zoom";
static_assert(std::string_view(kCameraModeKey) == ADVANCED_CAMERA_MODE_KEY &&
              std::string_view(kCameraZoomKey) == ADVANCED_CAMERA_ZOOM_KEY);
inline constexpr char kGraphicsCardKey[] = "graphics_card";
// Which renderer and Vulkan level run the game (gpu/shim/dcp_renderer.h, the same keys); read when the game starts.
inline constexpr char kRendererKey[] = "renderer";
inline constexpr char kAntiAliasingKey[] = "smaa";
inline constexpr char kAnisotropyKey[] = "anisotropy";
inline constexpr char kTextLanguageKey[] = "text_language";
// The language of the launcher itself, English or Portuguese (Brazil); no Options row. See LauncherLanguageKey.
inline constexpr char kLauncherLanguageKey[] = "launcher_language";
// Frames per second reaching the screen (30, 60, 90, 120, 144, 165, 240; 0 is Unlimited); the game's logic stays at 59.94 Hz
// and a rate above 60 shows the last frame again (gpu/shim/dcp_frame_pacing.h).
inline constexpr char kFrameRateKey[] = "frame_rate";
inline constexpr char kShowFpsTitleKey[] = "show_fps_title";
inline constexpr char kShowResolutionTitleKey[] = "show_resolution_title";
inline constexpr char kShowFrameCounterKey[] = "show_fps";
// Keeps the run log of normal sessions; crash logs are kept whatever it says.
inline constexpr char kDetailedLoggingKey[] = "detailed_logging";
// Which controller's buttons the game's prompts show; the launcher keeps the installed archives in step with it.
inline constexpr char kControllerPromptsKey[] = "controller_prompts";
// Replaces the Giant Spider's pictures with a simplified creature; the launcher keeps the installed archive in step with it.
inline constexpr char kArachnophobiaSafeModeKey[] = "arachnophobia_safe_mode";
// The language of the game's spoken voices (default, english, japanese; dcp_voice.h); read when the game starts.
inline constexpr char kVoiceLanguageKey[] = "voice_language";
// The setting Voice Language replaced, read only while voice_language is absent: 1 resolves to Japanese.
inline constexpr char kLegacyJapaneseNpcVoicesKey[] = "dcp_japanese_npc_voices";
// Skips the startup logos and the opening; the title screen follows (src/skip_intro.h).
inline constexpr char kSkipIntroKey[] = "skip_intro";
// Circle confirms and Cross cancels in the menus (src/menu_buttons.h).
inline constexpr char kJapaneseMenuButtonsKey[] = "japanese_menu_buttons";
// Forwards the game's vibration requests to the controllers (src/runtime_pad.c); On by default.
inline constexpr char kControllerRumbleKey[] = "controller_rumble";
// Trades Cross with Circle and Square with Triangle on every gamepad (src/dcp_pad_face.h); Off by default.
inline constexpr char kNintendoControlsKey[] = "nintendo_controls";
// Earlier per-player keys: read once, folded into kNintendoControlsKey and dropped on the next write.
inline constexpr const char* kLegacyNintendoControlsKeys[] = {"nintendo_controls_p1", "nintendo_controls_p2",
                                                              "nintendo_controls_p3", "nintendo_controls_p4"};
// Which player the desktop keyboard plays: auto, 1 to 4 or disabled (src/dcp_keyboard_player.h); read when the game starts.
inline constexpr char kKeyboardPlayerKey[] = "keyboard_player";
// The player each controller model was assigned, "<model key>:<player1..4|disabled>" entries joined by commas; models that
// are not listed are Auto (src/dcp_pad_assign.h). Desktop only; read when the game starts.
inline constexpr char kControllerAssignmentsKey[] = "controller_assignments";
// L1 + R1 + Options held for two seconds closes the game (src/dcp_exit_shortcut.h); On by default.
inline constexpr char kControllerExitShortcutKey[] = "controller_exit_shortcut";
inline constexpr char kMouseControlsKey[] = "mouse_controls";
inline constexpr char kMouseSensitivityKey[] = "mouse_pointer_sensitivity";
inline constexpr char kMousePointerModeKey[] = "mouse_pointer_mode";
// Steam Deck Gaming Mode: Auto drives the game's pointer from the trackpad without holding Pointer Control (src/dcp_trackpad.h).
inline constexpr char kMouseSteamDeckTrackpadKey[] = "mouse_steam_deck_trackpad";
// How a physical touchscreen moves the game's pointer (src/dcp_touchscreen.h, src/touch_absolute.h). Applies at the next game start.
inline constexpr char kTouchscreenModeKey[] = "touchscreen_mode";
inline constexpr char kTouchscreenModePs4Touchpad[] = "ps4_touchpad";
inline constexpr char kTouchscreenModePsVitaDirectTouch[] = "ps_vita_direct_touch";
// The game's own story skip and tutorial questions for every new character (src/skip_offers.h).
inline constexpr char kStorySkipOfferKey[] = "story_skip_offer";
inline constexpr char kTutorialSkipOfferKey[] = "tutorial_skip_offer";
// Shows every Gallery picture while on, without changing the save (src/gallery_unlock.h).
inline constexpr char kUnlockGalleryKey[] = "unlock_gallery";
// The Boss Battle row of the Dragon's Haven Inn menu (src/boss_battle.h); Off by default.
inline constexpr char kEnableBossBattleKey[] = "enable_boss_battle";
// AI companions cook at the camp (src/ai_cooking.h); Off by default.
inline constexpr char kAiCompanionCookingKey[] = "ai_companion_cooking";
// Stop Cooking Timer: the camp countdown holds its value (src/cooking_timer.h); Off by default.
inline constexpr char kStopCookingTimerKey[] = "stop_cooking_timer";
// Share Boss Battle Statistics (src/boss_battle_telemetry.h): Off by default, independent of Online Play.
inline constexpr char kShareBossBattleStatisticsKey[] = "share_boss_battle_statistics";
// Share Device Diagnostics (Android): one anonymous report per finished game run; Off by default.
inline constexpr char kShareDeviceDiagnosticsKey[] = "share_device_diagnostics";
// Quad Rendering (Android): the Vulkan route for quad lists; default and tessellation are the same route.
inline constexpr char kQuadListRouteKey[] = "quad_list_route";
// Android Performance Hints (android/native/dcp_adpf.h): Off by default; needs Android 13.
inline constexpr char kAndroidPerformanceHintsKey[] = "android_performance_hints";
// The controller chord that toggles Character Highlight for the player its controller drives (src/character_highlight_core.h).
inline constexpr char kControllerCharacterHighlightKey[] = "controller_character_highlight";
// The controller shortcut that opens the Comms Wheel in online rooms (src/dcp_comms.h).
inline constexpr char kControllerCommsWheelKey[] = "controller_comms_wheel";
// Labyrinth of Chaos, and Ultimate with Tower of Mirages, once the Stables are open (src/endgame_unlocks.h).
inline constexpr char kUnlockLabyrinthKey[] = "unlock_labyrinth";
inline constexpr char kUnlockUltimateTowerKey[] = "unlock_ultimate_tower";
// Trophy notifications in the game (src/trophies/trophy_notice.h); the Trophies page and the F1 Trophies page.
inline constexpr char kTrophyNotificationsKey[] = "trophy_notifications";
inline constexpr char kTrophyNotificationPositionKey[] = "trophy_notification_position";
inline constexpr char kTrophyNotificationDurationKey[] = "trophy_notification_duration";
inline constexpr char kTrophyNotificationSizeKey[] = "trophy_notification_size";
inline constexpr char kTrophyNotificationSoundKey[] = "trophy_notification_sound";
inline constexpr char kTrophyNotificationVolumeKey[] = "trophy_notification_volume";
// Windows, on: Play starts the game as a separate process that overlay programs can attach to (game_process.h).
inline constexpr char kAllowOverlayProgramsKey[] = "allow_overlay_programs";
inline constexpr char kLauncherXKey[] = "launcher_x";
inline constexpr char kLauncherYKey[] = "launcher_y";
inline constexpr char kLauncherWidthKey[] = "launcher_width";
inline constexpr char kLauncherHeightKey[] = "launcher_height";
inline constexpr char kLauncherMaximizedKey[] = "launcher_maximized";
inline constexpr char kLauncherFullscreenKey[] = "launcher_fullscreen";

inline constexpr int kDefaultWindowWidth = 1920;
inline constexpr int kDefaultWindowHeight = 1080;

struct PresentationChoice {
    std::string_view key;
    std::string_view name;
};

// How the rendered frame fits the window or display, in launcher order; the first is the default.
inline constexpr PresentationChoice kPresentationChoices[] = {
    {"letterbox", "Letterbox"},
    {"stretch", "Stretch"},
};
inline constexpr char kDefaultPresentation[] = "letterbox";

struct RendererChoice {
    std::string_view key;
    std::string_view name;
};

inline constexpr RendererChoice kRendererChoices[] = {
    {"auto", "Auto (Recommended)"},
    {"vulkan13", "Vulkan 1.3"},
    {"vulkan12", "Vulkan 1.2 (Experimental)"},
    {"vulkan11", "Vulkan 1.1 (Experimental)"},
    {"opengl", "OpenGL (Experimental)"},
#ifdef _WIN32
    {"d3d11", "Direct3D 11 (Experimental)"},
#endif
};
inline constexpr char kDefaultRenderer[] = "auto";

using Values = std::map<std::string, std::string, std::less<>>;

struct ManagedSetting {
    std::string_view key;
    std::string_view default_value;
};

// Every setting the launcher stores, with the value the game uses when the file does not set it.
std::span<const ManagedSetting> ManagedSettings();

// The launcher window's own placement, kept apart from the game's window settings and from Reset.
bool IsLauncherPlacementSetting(std::string_view key);

// False for a value the game would not accept for the key (it uses the default then, and so does the launcher).
bool IsValidSetting(std::string_view key, std::string_view value);

std::string FrameRateLabel(int fps);

// Pending launcher edits over the saved values. Nothing is written until Save() or SaveNow(); lines of the file
// the launcher does not manage (other keys, comments) are kept as they are.
class LauncherSettings final : public trg::SettingsStore {
public:
    explicit LauncherSettings(std::filesystem::path file);

    std::string Get(std::string_view key, std::string_view def = {}) const override;
    void Set(std::string_view key, std::string value) override;
    bool Has(std::string_view key) const { return pending_.find(key) != pending_.end(); }
    bool Save() override;
    void ResetToDefaults() override;

    // Writes some settings now and leaves the other pending edits pending.
    bool SaveNow(const Values& values);

    const std::filesystem::path& file() const { return file_; }

private:
    bool WriteFile(const Values& changes);

    std::filesystem::path file_;
    Values saved_;
    Values pending_;
    // The file still holds the retired vulkan_compatibility key; the next write folds it into renderer.
    bool legacy_renderer_ = false;
    std::string migrated_renderer_;
    bool legacy_nintendo_ = false;
};

// Online Play keeps every saved cheat Off, both multipliers included. True when a setting changed (pending until Save).
bool TurnCheatsOff(trg::SettingsStore& settings);

// A saved text_language that is not one of `languages` (not empty) becomes the first of them. True when it changed
// (pending until Save).
bool NormalizeTextLanguage(trg::SettingsStore& settings, std::span<const TextLanguage> languages);

// The launcher shows only English and Portuguese (Brazil). Menu & Subtitles (`game_language_key`) changes it only when it
// is one of those two; any other game language leaves the remembered one, English when there is none.
std::string_view LauncherLanguageKey(const trg::SettingsStore& settings, std::string_view game_language_key);
// Remembers the launcher language that `game_language_key` sets. True when it changed (pending until Save).
bool RememberLauncherLanguage(trg::SettingsStore& settings, std::string_view game_language_key);

// The launcher opens when the game files are not ready, or when the setting is On or Shift is held, unless it was
// skipped once. A game that is not ready always shows it: it is where the files are installed.
bool LauncherWanted(bool game_ready, bool show_setting, bool shift_held, bool skip_once);

// The saved Voice Language key with the legacy rule applied (dcp_voice_language_resolve).
std::string VoiceLanguageSetting(const LauncherSettings& settings);

// Whether the saved Aspect Ratio is Automatic (Match Display): the shape follows the selected display.
bool AspectRatioIsAutomatic(const trg::SettingsStore& settings);

// True Aspect Ratio as the game applies it: the saved choice, or On while Automatic is selected and the choice was never made.
bool TrueAspectRatioSetting(const LauncherSettings& settings);

// The "Settings:" lines of the run log (dcp_log_settings_summary).
std::string SettingsSummary(const LauncherSettings& settings, const GameBuild* build,
                            std::span<const TextLanguage> languages, const DcpRunSettings* run);

} // namespace dcp
