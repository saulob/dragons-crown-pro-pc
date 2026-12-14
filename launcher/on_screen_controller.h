// Android's On-screen Controller on the launcher, stored where the game screen reads it: `mode` in its
// touch/controls.properties (TouchSettings.java).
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

// user_dir is <files>/game/user; the game screen keeps <files>/touch/controls.properties.
inline std::filesystem::path OnScreenControllerFile(const std::filesystem::path& user_dir) {
    return user_dir.parent_path().parent_path() / "touch" / "controls.properties";
}

inline bool OnScreenControllerOn(const trg::SettingsStore& touch) { return touch.Get("mode") != "off"; }

inline void OnScreenControllerRow(trg::Ui& ui, trg::TextFileSettings& touch) {
    ui.Row(kOnScreenControllerName, kOnScreenControllerHelp);
    const int chosen = ui.Segmented("on_screen_controller", {"Off", "On"}, OnScreenControllerOn(touch) ? 1 : 0);
    if (chosen < 0) return;
    std::error_code ignored; // Save reports a folder that could not be made
    std::filesystem::create_directories(PathFromUtf8(touch.path()).parent_path(), ignored);
    touch.Set("mode", chosen == 1 ? "on" : "off");
    if (!touch.Save()) ui.SetStatus(kOnScreenControllerNotSaved);
}

} // namespace dcp

#endif
