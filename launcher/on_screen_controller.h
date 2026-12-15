// Android's On-screen Controller and Show Settings Button on the launcher, stored where the game screen reads them:
// `mode` and `settings_button` in its touch/controls.properties (TouchSettings.java).
#ifndef DCP_ON_SCREEN_CONTROLLER_H
#define DCP_ON_SCREEN_CONTROLLER_H

#include <filesystem>
#include <system_error>

#include <trg/launcher.h>
#include <trg/settings.h>

#include "utf8.h"

namespace dcp {

inline constexpr char kOnScreenControllerName[] = "On-screen Controller";
inline constexpr char kOnScreenControllerHelp[] =
    "Show virtual controls during gameplay, even when a physical controller is connected.";
inline constexpr char kOnScreenControllerNotSaved[] = "The On-screen Controller setting could not be saved.";
inline constexpr char kSettingsButtonName[] = "Show Settings Button";
inline constexpr char kSettingsButtonHelp[] =
    "The button at the top of the game screen that opens the game menu. When Off, the Android Back gesture or button opens it.";
inline constexpr char kSettingsButtonNotSaved[] = "The Show Settings Button setting could not be saved.";

// user_dir is <files>/game/user; the game screen keeps <files>/touch/controls.properties.
inline std::filesystem::path OnScreenControllerFile(const std::filesystem::path& user_dir) {
    return user_dir.parent_path().parent_path() / "touch" / "controls.properties";
}

inline bool OnScreenControllerOn(const trg::SettingsStore& touch) { return touch.Get("mode") != "off"; }

inline bool SettingsButtonOn(const trg::SettingsStore& touch) { return touch.Get("settings_button") != "off"; }

// The game screen rewrites the file while the launcher's process lives on: it is read again when the page was not
// drawn in the previous frame, so a stale copy never overwrites what the game saved.
inline void ReloadTouchSettingsOnEntry(trg::TextFileSettings& touch, int frame, int& drawn) {
    if (frame - drawn > 1) touch.Load();
    drawn = frame;
}

inline void TouchSwitchRow(trg::Ui& ui, trg::TextFileSettings& touch, const char* id, const char* key, bool on,
                           const char* not_saved) {
    const int chosen = ui.Segmented(id, {"Off", "On"}, on ? 1 : 0);
    if (chosen < 0) return;
    std::error_code ignored; // Save reports a folder that could not be made
    std::filesystem::create_directories(PathFromUtf8(touch.path()).parent_path(), ignored);
    touch.Set(key, chosen == 1 ? "on" : "off");
    if (!touch.Save()) ui.SetStatus(not_saved);
}

inline void OnScreenControllerRow(trg::Ui& ui, trg::TextFileSettings& touch) {
    ui.Row(kOnScreenControllerName, kOnScreenControllerHelp);
    TouchSwitchRow(ui, touch, "on_screen_controller", "mode", OnScreenControllerOn(touch), kOnScreenControllerNotSaved);
}

inline void SettingsButtonRow(trg::Ui& ui, trg::TextFileSettings& touch) {
    ui.Row(kSettingsButtonName, kSettingsButtonHelp);
    TouchSwitchRow(ui, touch, "settings_button", "settings_button", SettingsButtonOn(touch), kSettingsButtonNotSaved);
}

} // namespace dcp

#endif
