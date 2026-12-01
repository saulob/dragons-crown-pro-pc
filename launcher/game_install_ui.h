#pragma once

#include <optional>

#include "install_source.h"

namespace dcp {

struct InstallSelection {
    InstallSource source;
    PackageKind kind;
};

std::optional<InstallSelection> InstallSourceMenu(bool open, PackageKind kind);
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
