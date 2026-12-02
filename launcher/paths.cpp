#include "paths.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "dcp_launcher.h"
#include "game_files.h"
#include "utf8.h"

namespace fs = std::filesystem;

namespace dcp {
namespace {

struct Defaults {
    GameRoots roots;
    fs::path user_dir;
    fs::path logs_dir;
};

Defaults DefaultsFor(const fs::path& exe_dir) {
    const fs::path build = exe_dir.parent_path().parent_path().parent_path();
    const bool in_build_tree = exe_dir.filename() == "bin" && exe_dir.parent_path().parent_path().filename() == "cmake" &&
                               build.filename() == "build";
    if (in_build_tree) {
        const fs::path root = build.parent_path();
        return {{root / "game" / "prepared", build / "image"}, root / "user", build / "logs"};
    }
    return {{exe_dir / "game" / "prepared", exe_dir / "game" / "image"}, exe_dir / "user", exe_dir / "logs"};
}

fs::path OrDefault(const std::string& given, const fs::path& fallback) {
    return given.empty() ? fallback : PathFromUtf8(given);
}

bool Copy(char (&out)[4096], const fs::path& path) {
    const std::string text = Utf8(path);
    if (text.size() >= sizeof(out)) {
        return false;
    }
    std::memcpy(out, text.c_str(), text.size() + 1);
    return true;
}

} // namespace

Paths ResolvePaths(const PathRequest& request, const fs::path& exe_dir, const fs::path& managed_data) {
    const Defaults defaults = managed_data.empty()
        ? DefaultsFor(exe_dir)
        : Defaults{{managed_data / "game" / "prepared", managed_data / "game" / "image"},
                   managed_data / "user", managed_data / "logs"};
    const PinnedBuild pin = PinnedBuildFromEnvironment(defaults.roots);
    const GamePaths active = pin.build ? BuildPaths(defaults.roots, *pin.build) : ActiveBuildPaths(defaults.roots);
    Paths paths;
    paths.error = pin.error;
    if (request.boot.empty()) {
        paths.image_dir = active.image_dir;
        paths.boot = paths.image_dir / "boot.bin";
    } else {
        paths.boot = PathFromUtf8(request.boot);
        paths.image_dir = paths.boot.has_parent_path() ? paths.boot.parent_path() : fs::path(".");
    }
    paths.content_profile = request.content_profile.empty() ? paths.image_dir / "content.bin"
                                                            : PathFromUtf8(request.content_profile);
    paths.app0 = OrDefault(request.app0, active.app0);
    paths.user_dir = OrDefault(request.user_dir, defaults.user_dir);
    paths.logs_dir = OrDefault(request.logs_dir, defaults.logs_dir);
    return paths;
}

} // namespace dcp

namespace dcp {
namespace {

fs::path RecompEnvironment(const char* name, [[maybe_unused]] const wchar_t* wide_name) {
#ifdef _WIN32
    const wchar_t* value = _wgetenv(wide_name);
    (void)name;
#else
    const char* value = std::getenv(name);
#endif
    return value ? fs::path(value) : fs::path{};
}

#ifdef _WIN32
bool CurrentExecutable(fs::path& exe) {
    std::wstring module(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (length == 0 || length >= module.size()) {
        return false;
    }
    exe = fs::path(module.substr(0, length));
    return true;
}
#else
bool CurrentExecutable(fs::path& exe) {
    std::error_code ec;
    exe = fs::read_symlink("/proc/self/exe", ec);
    return !ec && exe.has_parent_path();
}
#endif

bool ExecutableDirectory(fs::path& dir) {
    fs::path exe;
    if (!CurrentExecutable(exe)) {
        return false;
    }
    dir = exe.parent_path();
    return true;
}

#ifndef _WIN32
bool Writable(const fs::path& dir) { return access(dir.c_str(), W_OK | X_OK) == 0; }

// The portable folder (game, user, logs): DCP_PORTABLE_DIR, else the folder holding the AppImage (the AppImage's own
// mount is read-only), else next to the executable. An AppImage in a read-only folder keeps its data under
// $XDG_DATA_HOME/DragonsCrownProPC.
fs::path PortableRoot(const fs::path& exe_dir) {
    if (const char* given = std::getenv("DCP_PORTABLE_DIR"); given && *given) {
        return PathFromUtf8(given);
    }
    const char* image = std::getenv("APPIMAGE");
    if (!image || !*image) {
        return exe_dir;
    }
    const fs::path beside = fs::path(PathFromUtf8(image)).parent_path();
    if (Writable(beside)) {
        return beside;
    }
    const char* data = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    const fs::path base = data && *data ? fs::path(data) : fs::path(home ? home : ".") / ".local" / "share";
    return base / "DragonsCrownProPC";
}
#endif

} // namespace

bool ExecutablePath(fs::path& exe) { return CurrentExecutable(exe); }

bool RecompLauncherManagesUpdates() {
    return RecompEnvironment("RECOMPLAUNCHER", L"RECOMPLAUNCHER") == "1";
}

fs::path RecompLauncherDataRoot(const fs::path& exe_dir, const fs::path& data, std::string& error) {
    error.clear();
    std::error_code ec;
    if (!data.is_absolute() || !fs::is_directory(data, ec)) {
        error = "RECOMPLAUNCHER_DATA must name an existing absolute directory.";
        return {};
    }
    const fs::path root = fs::canonical(data, ec);
    if (ec) {
        error = "Cannot resolve RECOMPLAUNCHER_DATA.";
        return {};
    }
    for (fs::path dir = fs::canonical(exe_dir, ec); !ec && !dir.empty() && dir != dir.parent_path();
         dir = dir.parent_path()) {
        if (fs::equivalent(root, dir, ec)) {
            error = "RECOMPLAUNCHER_DATA cannot contain the executable.";
            return {};
        }
    }
    if (ec || root == root.root_path()) {
        error = "Cannot use RECOMPLAUNCHER_DATA as the writable game directory.";
        return {};
    }
    return root;
}
} // namespace dcp

extern "C" int dcp_logs_directory(const char* logs_dir, const char* log_file, char* out, size_t size) {
    if (!out || size == 0) {
        return 0;
    }
    fs::path directory = logs_dir && *logs_dir ? dcp::PathFromUtf8(logs_dir) : fs::path();
    if (log_file && *log_file) {
        std::error_code ec;
        const fs::path file = dcp::PathFromUtf8(log_file);
        const fs::path absolute = fs::absolute(file, ec);
        directory = (ec ? file : absolute).parent_path();
    }
    if (directory.empty()) {
        return 0;
    }
    const std::string text = dcp::Utf8(directory);
    if (text.size() >= size) {
        return 0;
    }
    std::memcpy(out, text.c_str(), text.size() + 1);
    return 1;
}

extern "C" int dcp_resolve_paths(const DcpPathRequest* request, DcpPaths* out) {
    out->error[0] = '\0';
    fs::path exe_dir;
    if (!dcp::ExecutableDirectory(exe_dir)) {
        return 0;
    }
    fs::path managed_data;
    if (dcp::RecompLauncherManagesUpdates()) {
        std::string error;
        managed_data = dcp::RecompLauncherDataRoot(
            exe_dir, dcp::RecompEnvironment("RECOMPLAUNCHER_DATA", L"RECOMPLAUNCHER_DATA"), error);
        if (managed_data.empty()) {
            std::snprintf(out->error, sizeof(out->error), "%s", error.c_str());
            return 0;
        }
    }
#ifndef _WIN32
    else {
        exe_dir = dcp::PortableRoot(exe_dir);
    }
#endif
    const auto text = [](const char* value) { return std::string(value ? value : ""); };
    const dcp::PathRequest asked{text(request->boot), text(request->content_profile), text(request->app0),
                                 text(request->user_dir), text(request->logs_dir)};
    const dcp::Paths paths = dcp::ResolvePaths(asked, exe_dir, managed_data);
    std::snprintf(out->error, sizeof(out->error), "%s", paths.error.c_str());
    if (!paths.error.empty()) {
        return 0;
    }
    return dcp::Copy(out->boot, paths.boot) && dcp::Copy(out->content_profile, paths.content_profile) &&
           dcp::Copy(out->app0, paths.app0) && dcp::Copy(out->image_dir, paths.image_dir) &&
           dcp::Copy(out->user_dir, paths.user_dir) && dcp::Copy(out->logs_dir, paths.logs_dir);
}
