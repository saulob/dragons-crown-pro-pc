#include "headless.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <system_error>
#include <vector>

#include "dcp_launcher.h"
#include "game_process.h"
#include "paths.h"
#include "pkg_extract.h"
#include "utf8.h"

namespace fs = std::filesystem;

namespace dcp {
namespace {

constexpr char kUsage[] = "Usage: dragons_crown_pro --install <PKG or extracted game folder> | "
                          "--install-update <update PKG> [--replace-complete-package] | "
                          "--switch-version <version folder> | --remove-updates --confirm | "
                          "--check-game | --dcp-prepare --game=PATH [--update=PATH]";

bool IsHeadlessOption(const std::string& argument) {
    return argument == "--install" || argument == "--install-update" || argument == "--switch-version" ||
           argument == "--remove-updates" || argument == "--check-game" || argument == "--dcp-prepare";
}

HeadlessCommand Invalid(std::string error) {
    HeadlessCommand command;
    command.kind = HeadlessKind::kInvalid;
    command.error = std::move(error);
    return command;
}

std::string WithoutEllipsis(std::string text) {
    while (!text.empty() && text.back() == '.') {
        text.pop_back();
    }
    return text;
}

std::string Megabytes(uint64_t bytes) { return std::to_string(bytes >> 20); }

// Reports every tenth of a phase; each install has its own state.
struct ProgressLines {
    const HeadlessOutput* output;
    int last_step = -1;
    int setup_step = 0;
    int setup_steps = 0;
    int setup_tenth = 0;

    void SetupProgress(int tenth, std::string_view text) {
        char fraction[24];
        setup_tenth = std::max(tenth, setup_tenth);
        const int percent = (setup_step * 100 + setup_tenth * 10) / setup_steps;
        std::snprintf(fraction, sizeof(fraction), "%d.%02d", percent / 100, percent % 100);
        output->out(std::string("progress ") + fraction + " " + std::string(text));
    }
};

std::string BuildName(const InstallResult& result) {
    if (result.build) {
        return result.build->label;
    }
    return result.detail;
}

void ReportFailure(const InstallResult& result, const HeadlessOutput& output) {
    const InstallMessage message = DescribeInstall(result.status);
    if (result.status == InstallStatus::kUnsupportedBuild) {
        output.err("Install: failed: " + message.title);
        for (const std::string& line : result.diagnostics) {
            output.err(line);
        }
        return;
    }
    output.err("Install: failed: " + message.title + ". " + message.text);
    if (!result.detail.empty()) {
        output.err("Install: " + result.detail);
    }
}

} // namespace

HeadlessCommand ParseHeadlessArguments(std::span<const std::string> args) {
    HeadlessCommand command;
    size_t named = args.size();
    for (size_t i = 0; i < args.size(); ++i) {
        if (IsHeadlessOption(args[i])) {
            named = i;
            break;
        }
    }
    if (named == args.size()) {
        return command;
    }
    if (named != 0) {
        return Invalid(args[named] + " cannot be combined with other arguments");
    }
    if (args[0] == "--dcp-prepare") {
        command.kind = HeadlessKind::kRecompPrepare;
        bool saw_update = false;
        for (const std::string& arg : args.subspan(1)) {
            if (arg.starts_with("--game=") && command.source.empty()) {
                command.source = arg.substr(7);
                if (PathFromUtf8(command.source).is_absolute()) continue;
            } else if (arg.starts_with("--update=") && !saw_update) {
                saw_update = true;
                command.update = arg.substr(9);
                if (command.update.empty() || PathFromUtf8(command.update).is_absolute()) continue;
            }
            return Invalid("Invalid or duplicate RecompLauncher setup argument: " + arg);
        }
        return command.source.empty() ? Invalid("--dcp-prepare needs --game=PATH") : command;
    }
    if (args[0] == "--check-game") {
        if (args.size() > 1) {
            return Invalid("--check-game takes no other arguments, got " + args[1]);
        }
        command.kind = HeadlessKind::kCheckGame;
        return command;
    }
    if (args[0] == "--remove-updates") {
        if (args.size() == 1) {
            return Invalid("--remove-updates is destructive and requires --confirm");
        }
        if (args.size() > 2) {
            return Invalid("--remove-updates takes only --confirm, got " + args[2]);
        }
        if (args[1] != "--confirm") {
            return Invalid("--remove-updates is destructive and requires --confirm, got " + args[1]);
        }
        command.kind = HeadlessKind::kRemoveUpdates;
        command.confirm = true;
        return command;
    }
    if (args[0] == "--switch-version") {
        if (args.size() < 2) {
            return Invalid("--switch-version needs the version folder name");
        }
        if (args.size() > 2) {
            return Invalid("--switch-version takes one version folder, got an extra argument " + args[2]);
        }
        if (args[1].empty() || args[1].starts_with("--")) {
            return Invalid("--switch-version needs the version folder name, got " +
                           (args[1].empty() ? "nothing" : args[1]));
        }
        command.kind = HeadlessKind::kSwitchVersion;
        command.source = args[1];
        return command;
    }
    if (args[0] == "--install") {
        if (args.size() < 2) {
            return Invalid("--install needs the PKG or the extracted game folder");
        }
        if (args.size() > 2) {
            return Invalid("--install takes one source, got an extra argument " + args[2]);
        }
        if (args[1].empty() || args[1].starts_with("--")) {
            return Invalid("--install needs the PKG or the extracted game folder, got " +
                           (args[1].empty() ? "nothing" : args[1]));
        }
        command.kind = HeadlessKind::kInstall;
        command.source = args[1];
        return command;
    }
    if (args[0] == "--install-update") {
        if (args.size() < 2) {
            return Invalid("--install-update needs the update PKG");
        }
        bool replace_complete_package = false;
        if (args.size() > 2) {
            if (args.size() == 3 && args[2] == "--replace-complete-package") {
                replace_complete_package = true;
            } else {
                return Invalid("--install-update takes one update PKG and optional --replace-complete-package, got " +
                               args[2]);
            }
        }
        if (args[1].empty() || args[1].starts_with("--")) {
            return Invalid("--install-update needs the update PKG, got " +
                           (args[1].empty() ? "nothing" : args[1]));
        }
        command.kind = HeadlessKind::kInstallUpdate;
        command.source = args[1];
        command.replace_complete_package = replace_complete_package;
        return command;
    }
    return Invalid("Unknown headless command: " + args[0]);
}

static const GameBuild* SourceBuild(const fs::path& source, std::span<const GameBuild> builds) {
    std::error_code ec;
    if (fs::is_directory(source, ec)) {
        const GameCheck check = CheckGameTree(source, builds);
        return check.state == GameFileState::kValid ? check.build : nullptr;
    }
    Package package;
    if (!package.Open(source).ok()) {
        return nullptr;
    }
    const GameCheck identity = CheckPackageIdentity(package.sfo(), builds);
    return identity.state == GameFileState::kValid ? identity.build : nullptr;
}

static int InstallHeadless(const fs::path& source, const GameRoots& roots, const HeadlessOutput& output,
                           std::span<const GameBuild> builds, int setup_step, int setup_steps,
                           PackageKind kind = PackageKind::kAny, bool replace_complete_package = false) {
    std::error_code ec;
    if (!fs::exists(source, ec)) {
        output.err("Install: failed: " + Utf8(source) + " does not exist");
        return kHeadlessFailed;
    }
    const auto progress = std::make_shared<ProgressLines>(ProgressLines{
        .output = &output, .setup_step = setup_step, .setup_steps = setup_steps});
    InstallHooks hooks;
    hooks.phase = [progress](const char* phase) {
        progress->last_step = -1;
        const std::string text = WithoutEllipsis(phase);
        if (progress->setup_steps) {
            progress->SetupProgress(0, text);
        } else {
            progress->output->out("Install: " + text);
        }
    };
    hooks.progress = [progress](uint64_t done, uint64_t total) {
        if (total == 0) {
            return true;
        }
        const int step = static_cast<int>(done * 10 / total);
        if (step > progress->last_step) {
            progress->last_step = step;
            if (step > 0) {
                const std::string amount = Megabytes(done) + " / " + Megabytes(total) + " MB";
                if (progress->setup_steps) {
                    progress->SetupProgress(std::min(step, 9), "Installing game files (" + amount + ")");
                } else {
                    progress->output->out("Install: " + std::to_string(step * 10) + "% " + amount);
                }
            }
        }
        return true;
    };
    hooks.expected = kind;
    hooks.replace_complete_package = replace_complete_package;
    const InstallResult result = InstallGame(source, roots, hooks, builds);
    if (!result.ok()) {
        ReportFailure(result, output);
        return kHeadlessFailed;
    }
    for (const std::string& line : result.site_report) {
        output.out(line);
    }
    const char* note = result.status == InstallStatus::kUpToDate    ? " (already installed)"
                       : result.status == InstallStatus::kActivated ? " (activated the installed build)"
                                                                    : "";
    output.out("Install: ready " + BuildName(result) + note);
    if (result.executable_match == ExecutableMatchKind::kCanonicalFingerprint) {
        output.out("Install: matched by canonical executable fingerprint " + result.eboot_canonical_sha256 + " (" +
                   ExecutableFormatName(result.executable_format) + ", file SHA-256 " + result.eboot_sha256 + ")");
    }
    if (setup_steps) {
        progress->SetupProgress(10, result.status == InstallStatus::kInstalled ? "Installed" : "Already built");
    }
    return kHeadlessOk;
}

int CheckGameHeadless(const GamePaths& paths, const HeadlessOutput& output, std::span<const GameBuild> builds) {
    const GameCheck check = CheckGameFiles(paths, builds, true);
    if (check.state != GameFileState::kValid || !check.build) {
        output.out("Game files: not ready");
        if (check.build) {
            output.out(std::string("Build: ") + check.build->label);
        }
        output.out(std::string("State: ") + StateName(check.state));
        if (!check.detail.empty()) {
            output.out("Reason: " + check.detail);
        }
        return kHeadlessFailed;
    }
    output.out("Game files: ready");
    output.out(std::string("Build: ") + check.build->label);
    output.out(std::string("Title ID: ") + check.build->title_id);
    output.out(std::string("Version: ") + check.build->version);
    if (check.executable_match == ExecutableMatchKind::kCanonicalFingerprint) {
        output.out("Executable: canonical match (" + std::string(ExecutableFormatName(check.executable_format)) +
                   ", canonical SHA-256 " + check.eboot_canonical_sha256 + ", file SHA-256 " + check.eboot_sha256 + ")");
    }
    return kHeadlessOk;
}

int RunHeadless(std::span<const std::string> args, const HeadlessOutput& output, const HeadlessPaths& locate,
                std::span<const GameBuild> builds, const std::function<bool()>& game_running) {
    const HeadlessCommand command = ParseHeadlessArguments(args);
    if (command.kind == HeadlessKind::kNone) {
        return -1;
    }
    if (command.kind == HeadlessKind::kInvalid) {
        output.err(command.error);
        output.err(kUsage);
        return kHeadlessUsage;
    }
    const bool prepare = command.kind == HeadlessKind::kRecompPrepare;
    const bool install = prepare || command.kind == HeadlessKind::kInstall || command.kind == HeadlessKind::kInstallUpdate ||
                         command.kind == HeadlessKind::kSwitchVersion || command.kind == HeadlessKind::kRemoveUpdates;
    if (prepare && !RecompLauncherManagesUpdates()) {
        output.err("--dcp-prepare requires RECOMPLAUNCHER=1 and RECOMPLAUNCHER_DATA.");
        return kHeadlessFailed;
    }
    if (install) {
        if (const char* pinned = std::getenv(kPinnedBuildVariable); pinned && *pinned) {
            output.err(std::string("Install: failed: ") + kPinnedBuildVariable + " pins the game build, so installing is off");
            return kHeadlessFailed;
        }
    }
    if (install && game_running && game_running()) {
        output.err("Install: failed: close the game before changing the installed game versions");
        return kHeadlessFailed;
    }
    GamePaths paths;
    std::string error;
    if (!locate(paths, error)) {
        (install ? output.err : output.out)(std::string(install ? "Install: failed" : "Game files: not ready") +
                                            ": cannot locate the game folders" + (error.empty() ? "" : ": " + error));
        return kHeadlessFailed;
    }
    if (command.kind == HeadlessKind::kCheckGame) {
        return CheckGameHeadless(paths, output, builds);
    }
    const GameRoots roots = RootsOf(paths);
    if (command.kind == HeadlessKind::kRemoveUpdates) {
        if (!command.confirm) {
            output.err("Remove updates: failed: --confirm is required");
            return kHeadlessUsage;
        }
        const GameBuild* active = LastPreparedBuild(roots, builds);
        if (!active) {
            output.err("Remove updates: failed: no game installed");
            return kHeadlessFailed;
        }
        const RemoveAllResult removed = RemoveInstalledUpdatesOf(roots, active->title_id, builds);
        if (!removed.ok()) {
            output.err("Remove updates: failed" + (removed.detail.empty() ? std::string() : ": " + removed.detail));
            return kHeadlessFailed;
        }
        output.out("Remove updates: ready");
        return kHeadlessOk;
    }
    if (command.kind == HeadlessKind::kSwitchVersion) {
        const GameBuild* target = nullptr;
        for (const GameBuild& build : builds) {
            if (build.folder == command.source) {
                target = &build;
                break;
            }
        }
        if (!target) {
            output.err("Switch version: failed: unknown version folder " + command.source);
            return kHeadlessFailed;
        }
        const InstallResult result = ActivateInstalledBuild(roots, *target, builds);
        if (!result.ok()) {
            ReportFailure(result, output);
            return kHeadlessFailed;
        }
        output.out("Switch version: ready " + std::string(target->label));
        return kHeadlessOk;
    }
    if (command.kind == HeadlessKind::kInstallUpdate) {
        return InstallHeadless(PathFromUtf8(command.source), roots, output, builds, 0, 0, PackageKind::kUpdate,
                               command.replace_complete_package);
    }
    if (command.kind == HeadlessKind::kInstall || prepare) {
        const int steps = !prepare ? 0 : command.update.empty() ? 1 : 2;
        const fs::path update = PathFromUtf8(command.update);
        const GameBuild* update_build = nullptr;
        if (steps == 2) {
            Package package;
            const PackageResult opened = package.Open(update);
            const GameCheck identity = opened.ok() ? CheckPackageIdentity(package.sfo(), builds) : GameCheck{};
            if (identity.state != GameFileState::kValid || identity.layer == 0) {
                output.err("Install: select a supported PS4 update PKG for --update.");
                return kHeadlessFailed;
            }
            update_build = identity.build;
            const GameBuild* base_build = SourceBuild(PathFromUtf8(command.source), builds);
            if (base_build && std::string_view(base_build->title_id) != update_build->title_id) {
                output.err("Install: the selected update PKG is for a different region.");
                return kHeadlessFailed;
            }
        }
        const int result = InstallHeadless(PathFromUtf8(command.source), roots, output, builds, 0, steps,
                                           PackageKind::kAny, false);
        if (result == kHeadlessOk && update_build) {
            const GameBuild* active = LastPreparedBuild(roots, builds);
            if (!active || std::string_view(active->title_id) != update_build->title_id) {
                output.err("Install: the selected update PKG is for a different region.");
                return kHeadlessFailed;
            }
            if (std::string_view(active->version) >= update_build->version) {
                output.out("progress 1.00 Already built");
                return kHeadlessOk;
            }
            return InstallHeadless(update, roots, output, builds, 1, steps, PackageKind::kUpdate, false);
        }
        return result;
    }
    return kHeadlessUsage;
}

} // namespace dcp

namespace {

#ifdef _WIN32
// The executable has no console of its own: print to the one it was started from when nothing is redirected.
void AttachParentConsole() {
    const auto usable = [](HANDLE handle) { return handle && handle != INVALID_HANDLE_VALUE; };
    const bool out = usable(GetStdHandle(STD_OUTPUT_HANDLE)), err = usable(GetStdHandle(STD_ERROR_HANDLE));
    if ((out && err) || !AttachConsole(ATTACH_PARENT_PROCESS)) {
        return;
    }
    if (!out) {
        std::freopen("CONOUT$", "w", stdout);
    }
    if (!err) {
        std::freopen("CONOUT$", "w", stderr);
    }
}
#endif

bool LocateActivePaths(dcp::GamePaths& paths, std::string& error) {
    static DcpPaths resolved;
    const DcpPathRequest request = {nullptr, nullptr, nullptr, nullptr, nullptr};
    if (!dcp_resolve_paths(&request, &resolved)) {
        error = resolved.error;
        return false;
    }
    paths.app0 = dcp::PathFromUtf8(resolved.app0);
    paths.image_dir = dcp::PathFromUtf8(resolved.image_dir);
    return true;
}

} // namespace

extern "C" int dcp_headless_run(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }
    if (dcp::ParseHeadlessArguments(args).kind == dcp::HeadlessKind::kNone) {
        return -1;
    }
#ifdef _WIN32
    AttachParentConsole();
#endif
    const auto line = [](FILE* stream) {
        return [stream](std::string_view text) {
            std::fwrite(text.data(), 1, text.size(), stream);
            std::fputc('\n', stream);
            std::fflush(stream);
        };
    };
    return dcp::RunHeadless(args, {line(stdout), line(stderr)}, LocateActivePaths, dcp::SupportedBuilds(), [] {
        std::filesystem::path exe;
        return dcp::ExecutablePath(exe) && dcp::OtherProcessRunning(exe);
    });
}
