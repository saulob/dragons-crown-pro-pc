#pragma once

#include <optional>

#include "install_source.h"
#include "mobile_dialog.h"

namespace dcp {

struct InstallSelection {
    InstallSource source;
    PackageKind kind;
};

struct InstallSourceDialog {
    MobileDialogStyle style;
    bool reinstall = false;
};

// The source choice under the button just drawn: a popup menu, or the mobile modal when `dialog` is given.
std::optional<InstallSelection> InstallSourceMenu(bool open, PackageKind kind, const InstallSourceDialog* dialog = nullptr);
bool RemoveVersionButton();

enum class RemoveVersionChoice { kNone, kConfirmed, kCancelled, kAcknowledged };

class RemoveVersionDialog {
public:
    void Request(const GameRoots& roots, const GameBuild& target, bool active, const char* blocked_reason,
                 std::span<const GameBuild> builds = SupportedBuilds());
    RemoveVersionChoice Draw(float scale);
    const GameBuild* target() const { return target_; }
    bool blocked() const { return blocked_; }
    const std::string& message() const { return message_; }

private:
    const GameBuild* target_ = nullptr;
    std::string message_;
    bool blocked_ = false;
    bool open_ = false;
};

} // namespace dcp
