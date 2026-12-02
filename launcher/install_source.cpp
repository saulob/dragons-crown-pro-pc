#include "install_source.h"

#include "localization/ui_text.h"

namespace dcp {

const char* InstallSourceLabel(InstallSource source) {
    return Tr(source == InstallSource::kPackage ? "From PKG file..." : "From extracted folder...");
}

const char* InstallSourceTitle(InstallSource source, PackageKind kind) {
    if (kind == PackageKind::kUpdate) {
        return source == InstallSource::kFolder ? "Select your Dragon's Crown Pro extracted update folder"
                                                : "Select your Dragon's Crown Pro update package";
    }
    return source == InstallSource::kFolder ? "Select your Dragon's Crown Pro extracted game folder"
                                            : "Select your Dragon's Crown Pro package";
}

std::string ChooseInstallSource(InstallSource source, const SourceChoosers& choosers, PackageKind kind) {
    const char* title = Tr(InstallSourceTitle(source, kind));
    if (source == InstallSource::kFolder) {
        return choosers.folder ? choosers.folder(title) : std::string();
    }
    return choosers.file ? choosers.file(title, {{Tr("PS4 packages (*.pkg)"), "*.pkg"}}) : std::string();
}

} // namespace dcp
