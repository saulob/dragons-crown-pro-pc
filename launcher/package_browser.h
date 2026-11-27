// The launcher's own chooser window: a modal list of folders and .pkg files, or of folders to choose one from, usable
// with the mouse, the keyboard and a controller. It stands in for the desktop's chooser where there is none.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

#include "file_browser.h"
#include "install_source.h"
#include "trg/launcher.h"

namespace dcp {

class PackageBrowser {
public:
    // A package starts at the folder that holds a .pkg (the program's folder, Downloads, a drive...), else the program's
    // folder; a game folder starts where the player last was, else at Home. `title` and `hint` replace the install
    // wording (English, drawn through Tr) for other folder choices.
    void Open(const std::filesystem::path& program_folder, InstallSource source = InstallSource::kPackage,
              std::string title = {}, std::string hint = {});
    // Chooses one file with one of `extensions` (".dat", ".zip"; any letter case), starting in `start_folder` (else Home).
    // "Show all files" lists the rest too. `title` and `hint` are English, drawn through Tr.
    void OpenFiles(const std::filesystem::path& start_folder, std::vector<std::string> extensions, std::string title,
                   std::string hint);
    bool active() const { return active_; }

    // Draws the window while it is open; returns the file, or the folder, once the player chose one. `font` is nullptr
    // for the current font.
    std::optional<std::filesystem::path> Draw(ImFont* font, float font_size, const trg::Theme& theme);

private:
    void Go(const std::filesystem::path& folder);

    bool active_ = false;
    bool popup_open_ = false;
    bool focus_list_ = false;
    bool show_all_ = false;
    InstallSource source_ = InstallSource::kPackage;
    std::vector<std::string> extensions_; // the files a file choice lists; .pkg for a package
    std::string title_;
    std::string hint_;
    std::filesystem::path folder_;
    std::vector<Place> places_;
    FolderListing listing_;
};

} // namespace dcp
