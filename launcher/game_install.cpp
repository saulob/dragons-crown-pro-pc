#include "game_install.h"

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
#include <cctype>
#include <chrono>
#include <fstream>
#include <optional>
#include <set>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "boot_image.h"
#include "build_diagnostics.h"
#include "cpk_patch.h"
#include "install_lock.h"
#include "localization/ui_text.h"
#include "pkg_extract.h"
#include "text_languages.h"
#include "utf8.h"

namespace dcp {
namespace {

namespace fs = std::filesystem;

constexpr uint64_t kSpaceMargin = 256ull << 20;
constexpr int kRenameAttempts = 10;

InstallResult Failure(InstallStatus status, std::string detail = {}) {
    InstallResult result;
    result.status = status;
    result.detail = std::move(detail);
    return result;
}

fs::path WithSuffix(const fs::path& dir, const char* suffix) {
    return dir.parent_path() / (dir.filename().native() + PathFromUtf8(suffix).native());
}

bool IsWithin(const fs::path& child, const fs::path& parent) {
    const fs::path relative = child.lexically_relative(parent);
    return !relative.empty() && *relative.begin() != "..";
}

fs::path Normal(const fs::path& path) {
    std::error_code ec;
    const fs::path absolute = fs::weakly_canonical(fs::absolute(path, ec), ec);
    return (ec ? path : absolute).lexically_normal();
}

// The antivirus scanner can hold a freshly written folder for a moment.
bool RenameWithRetry(const fs::path& from, const fs::path& to) {
    for (int attempt = 0; attempt < kRenameAttempts; ++attempt) {
        std::error_code ec;
        fs::rename(from, to, ec);
        if (!ec) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    return false;
}

// Hard links need both paths on one volume: the drive on Windows, the device of the nearest existing folder elsewhere.
bool SameVolume(const fs::path& a, const fs::path& b) {
#ifdef _WIN32
    return a.root_name() == b.root_name();
#else
    const auto device = [](fs::path path) {
        std::error_code ec;
        while (!path.empty() && !fs::exists(path, ec)) {
            path = path.parent_path();
        }
        struct stat info;
        return !path.empty() && stat(path.c_str(), &info) == 0 ? std::optional<dev_t>(info.st_dev) : std::nullopt;
    };
    const auto first = device(a), second = device(b);
    return first && second && *first == *second;
#endif
}

bool IsLinkOrJunction(const fs::path& path) {
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(path, ec))) {
        return true;
    }
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return false;
#endif
}

bool RemoveReparsePoint(const fs::path& path, std::error_code& ec) {
#ifdef _WIN32
    if (RemoveDirectoryW(path.c_str()) || DeleteFileW(path.c_str())) {
        return true;
    }
    ec = std::error_code(static_cast<int>(GetLastError()), std::system_category());
    return false;
#else
    return fs::remove(path, ec);
#endif
}

// A link or junction is removed itself, never followed.
bool RemoveOwnedTree(const fs::path& path, std::error_code& ec) {
    ec.clear();
    if (IsLinkOrJunction(path)) {
        return RemoveReparsePoint(path, ec);
    }
    if (!fs::exists(fs::symlink_status(path, ec))) {
        if (ec == std::errc::no_such_file_or_directory) ec.clear();
        return !ec;
    }
#ifdef _WIN32
    if (fs::is_directory(path, ec)) {
        for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
            if (!RemoveOwnedTree(it->path(), ec)) return false;
        }
    }
    if (!ec) fs::remove(path, ec);
#else
    fs::remove_all(path, ec);
#endif
    return !ec;
}

bool HasProtectedSegment(const fs::path& path) {
    for (const fs::path& part : path) {
        std::string name = Utf8(part);
        for (char& ch : name) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        if (name == ".git" || name == ".claude") {
            return true;
        }
    }
    return false;
}

bool UnsafeSourcePath(const fs::path& path) {
    return path.empty() || path == "." || path == ".." || HasProtectedSegment(path);
}

bool SafeDestinationRoot(const fs::path& root) {
    if (root.empty() || !root.is_absolute() || HasProtectedSegment(root)) {
        return false;
    }
    std::error_code ec;
    const fs::path norm = fs::weakly_canonical(root, ec).lexically_normal();
    if (ec || norm.empty() || !norm.is_absolute() || norm == norm.root_path() || HasProtectedSegment(norm)) {
        return false;
    }
    if (fs::exists(norm / ".git", ec) || ec || fs::exists(norm / ".claude", ec) || ec) {
        return false;
    }
    const fs::path cwd = fs::current_path(ec);
    return !ec && !IsWithin(Normal(cwd), norm);
}

bool SafeDestinationRoots(const GameRoots& roots) {
    if (!SafeDestinationRoot(roots.prepared) || !SafeDestinationRoot(roots.image)) {
        return false;
    }
    const fs::path prepared = Normal(roots.prepared);
    const fs::path image = Normal(roots.image);
    return prepared != image && !IsWithin(prepared, image) && !IsWithin(image, prepared);
}

// One installation change at a time across processes and threads; the same thread may take it again.
class InstallLock {
public:
    explicit InstallLock(const GameRoots& roots) {
        if (!SafeDestinationRoots(roots)) {
            unsafe_ = true;
            return;
        }
        lock_.emplace(roots.prepared.parent_path() / "install.lock");
    }
    bool held() const { return lock_ && lock_->held(); }
    bool unsafe() const { return unsafe_; }

private:
    std::optional<FileLock> lock_;
    bool unsafe_ = false;
};

InstallResult BusyFailure() {
    return Failure(InstallStatus::kBusy, "another installation change is running");
}

bool IsUpdateBuild(const GameBuild& build) {
    return build.layers.size() > 1;
}

// An existing folder is only replaced when it is empty or already holds what the installer writes there.
bool IsReplaceable(const fs::path& dir, const char* own_file) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) {
        return true;
    }
    return fs::is_directory(dir, ec) && (fs::is_empty(dir, ec) || fs::exists(dir / own_file, ec));
}

class StagingGuard {
public:
    explicit StagingGuard(fs::path dir) : dir_(std::move(dir)) {}
    ~StagingGuard() {
        if (armed_) {
            std::error_code ec;
            RemoveOwnedTree(dir_, ec);
        }
    }
    void Release() { armed_ = false; }

private:
    fs::path dir_;
    bool armed_ = true;
};

struct SourceFile {
    fs::path relative;
    uint64_t size;
};

// Skipped as scripts/game_view.py skips them: extraction leftovers and an earlier preparation's marker.
bool IsSkipped(const fs::path& name) {
    const std::string text = Utf8(name);
    return text == ".pkg_extracted" || text == kPreparedMarker || (text.size() > 5 && text.ends_with(".part"));
}

std::string JsonQuote(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

struct CopyContext {
    const InstallHooks* hooks;
    uint64_t done, total;
    bool cancelled;
};

enum class Transfer { kLinked, kCopied, kCancelled, kFailed };

#ifdef _WIN32
DWORD CALLBACK CopyProgress(LARGE_INTEGER, LARGE_INTEGER transferred, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD,
                            HANDLE, HANDLE, LPVOID data) {
    auto* context = static_cast<CopyContext*>(data);
    if (context->hooks->progress &&
        !context->hooks->progress(context->done + uint64_t(transferred.QuadPart), context->total)) {
        context->cancelled = true;
        return PROGRESS_CANCEL;
    }
    return PROGRESS_CONTINUE;
}

// A hard link costs no space; another drive gets a copy.
Transfer TransferFile(const fs::path& from, const fs::path& to, CopyContext& copy, std::string& error) {
    if (CreateHardLinkW(to.c_str(), from.c_str(), nullptr)) {
        return Transfer::kLinked;
    }
    if (CopyFileExW(from.c_str(), to.c_str(), CopyProgress, &copy, nullptr, COPY_FILE_FAIL_IF_EXISTS)) {
        return Transfer::kCopied;
    }
    error = "error " + std::to_string(GetLastError());
    return copy.cancelled ? Transfer::kCancelled : Transfer::kFailed;
}
#else
Transfer TransferFile(const fs::path& from, const fs::path& to, CopyContext& copy, std::string& error) {
    std::error_code ec;
    fs::create_hard_link(from, to, ec);
    if (!ec) {
        return Transfer::kLinked;
    }
    std::ifstream in(from, std::ios::binary);
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!in || !out) {
        error = "cannot open the file";
        return Transfer::kFailed;
    }
    std::vector<char> block(1u << 20);
    uint64_t transferred = 0;
    while (in.read(block.data(), std::streamsize(block.size())).gcount() > 0) {
        out.write(block.data(), in.gcount());
        transferred += uint64_t(in.gcount());
        if (!out) {
            error = "cannot write the file";
            return Transfer::kFailed;
        }
        if (copy.hooks->progress && !copy.hooks->progress(copy.done + transferred, copy.total)) {
            copy.cancelled = true;
            return Transfer::kCancelled;
        }
    }
    if (!in.eof() || !out.flush()) {
        error = "cannot copy the file";
        return Transfer::kFailed;
    }
    return Transfer::kCopied;
}
#endif

InstallStatus FromCheck(const GameCheck& check) {
    switch (check.state) {
    case GameFileState::kValid: return InstallStatus::kInstalled;
    case GameFileState::kMissing: return InstallStatus::kIncomplete;
    case GameFileState::kReadError: return InstallStatus::kReadFailed;
    case GameFileState::kDifferentVersion:
        return check.detail.starts_with("param.sfo TITLE_ID") || check.detail.starts_with("param.sfo CONTENT_ID")
                   ? InstallStatus::kWrongGame
                   : InstallStatus::kWrongVersion;
    }
    return InstallStatus::kIncomplete;
}

// A Dragon's Crown Pro the port does not support is reported with its diagnostics; anything else keeps its failure.
InstallResult UnsupportedOrFailure(const GameCheck& check, const GameSource& source, const std::string& sfo) {
    if (check.state == GameFileState::kDifferentVersion) {
        UnsupportedReport report = DiagnoseUnsupportedBuild(source, sfo);
        if (report.dragons_crown) {
            InstallResult result = Failure(InstallStatus::kUnsupportedBuild, check.detail);
            result.diagnostics = std::move(report.lines);
            result.recognized = report.recognized;
            if (report.recognized) {
                result.detail = std::string(report.recognized->label) + " was recognized, but this executable variant is not supported yet: " + check.detail;
            }
            return result;
        }
        if (!report.rejection.empty()) {
            return Failure(FromCheck(check), check.detail + "; " + report.rejection);
        }
    }
    return Failure(FromCheck(check), check.detail);
}

InstallResult UnsupportedOrFailure(const GameCheck& check, const fs::path& folder) {
    if (check.state != GameFileState::kDifferentVersion) {
        return Failure(FromCheck(check), check.detail);
    }
    const std::unique_ptr<GameSource> source = OpenFolderSource(folder);
    std::vector<uint8_t> sfo;
    source->Read("sce_sys/param.sfo", 1u << 20, sfo);
    return UnsupportedOrFailure(check, *source, std::string(sfo.begin(), sfo.end()));
}

// The folders the installer writes: the prepared game and the boot image, each with a staging and a backup folder.
struct Layout {
    explicit Layout(const GamePaths& target)
        : app0(Normal(target.app0)), image(Normal(target.image_dir)), app0_stage(WithSuffix(app0, ".install-temp")),
          app0_backup(WithSuffix(app0, ".install-backup")), image_stage(WithSuffix(image, ".install-temp")),
          image_backup(WithSuffix(image, ".install-backup")) {}

    bool Overlaps(const fs::path& source) const {
        for (const fs::path& own : {app0, app0_stage, app0_backup, WithSuffix(app0, ".install-update"),
                                    WithSuffix(app0, ".install-removing"), image, image_stage, image_backup,
                                    WithSuffix(image, ".install-removing")}) {
            if (source == own || IsWithin(source, own) || IsWithin(own, source)) {
                return true;
            }
        }
        return false;
    }

    fs::path app0, image, app0_stage, app0_backup, image_stage, image_backup;
};

// A source inside, or holding, the folders of any supported build is refused before it is read.
bool OverlapsAnyBuild(const fs::path& source, const GameRoots& roots, std::span<const GameBuild> builds) {
    for (const GameBuild& build : builds) {
        if (Layout(BuildPaths(roots, build)).Overlaps(source)) {
            return true;
        }
    }
    return false;
}

// Creates the parent folders, checks the free space and clears old staging folders.
InstallResult PrepareStaging(const Layout& layout, uint64_t needed) {
    std::error_code ec;
    for (const fs::path& dir : {layout.app0.parent_path(), layout.image.parent_path()}) {
        fs::create_directories(dir, ec);
        if (ec) {
            return Failure(InstallStatus::kWriteFailed, "cannot create " + Utf8(dir) + ": " + ec.message());
        }
    }
    const fs::space_info space = fs::space(layout.app0.parent_path(), ec);
    if (!ec && needed && space.available < needed + kSpaceMargin) {
        return Failure(InstallStatus::kNoSpace,
                       "needs " + std::to_string(needed) + " bytes, " + std::to_string(space.available) + " available");
    }
    for (const fs::path& dir : {layout.app0_stage, layout.image_stage}) {
        if (!RemoveOwnedTree(dir, ec) || fs::exists(dir, ec)) {
            return Failure(InstallStatus::kWriteFailed, "cannot clear " + Utf8(dir));
        }
    }
    return {};
}

// The marker scripts/game_view.py writes, so the development tools see an installed game as prepared. A marker that is
// a link into an installed game is removed, not written through.
bool WriteMarker(const fs::path& app0, const fs::path& source, size_t linked, size_t copied, const GameBuild& build,
                 const char* scope) {
    std::error_code ec;
    fs::remove(app0 / kPreparedMarker, ec);
    std::ofstream marker(app0 / kPreparedMarker, std::ios::binary | std::ios::trunc);
    marker << "{\n  \"layers\": [\n    " << JsonQuote(Utf8(source)) << "\n  ],\n  \"description\": \""
           << build.title_id << ' ' << build.version << "\",\n  \"link\": " << linked << ",\n  \"copy\": " << copied
           << ",\n  \"replaced\": 0,\n  \"version\": \"" << build.version << "\",\n  \"scope\": \"" << scope << "\"\n}";
    return bool(marker.flush());
}

InstallResult Activate(const Layout& layout, StagingGuard& app0_guard, StagingGuard* image_guard);

// Builds the boot image from the staged game, checks both and swaps them in. Until the swap the current installation
// is untouched; a failed swap puts it back.
InstallResult BuildAndActivate(const Layout& layout, StagingGuard& app0_guard, StagingGuard& image_guard,
                               const InstallHooks& hooks, std::span<const GameBuild> builds, const GameBuild& build,
                               uint64_t total) {
    const auto phase = [&](const char* text) {
        if (hooks.phase) {
            hooks.phase(text);
        }
    };
    phase("Preparing the game...");
    if (const std::string error = BuildBootImage(layout.app0_stage, layout.image_stage); !error.empty()) {
        return Failure(InstallStatus::kPrepareFailed, error);
    }

    phase("Verifying the installation...");
    const GameCheck installed = CheckGameFiles({layout.app0_stage, layout.image_stage}, builds);
    if (installed.state != GameFileState::kValid || installed.build != &build) {
        return Failure(InstallStatus::kPrepareFailed, installed.detail);
    }
    if (hooks.progress && !hooks.progress(total, total)) {
        return Failure(InstallStatus::kCancelled);
    }
    phase("Finishing...");
    return Activate(layout, app0_guard, &image_guard);
}

// Puts the staged folders in place of the installed ones; without an image the installed image is removed, since it
// was built from another installation. A failed step puts the installed folders back.
InstallResult Activate(const Layout& layout, StagingGuard& app0_guard, StagingGuard* image_guard) {
    std::error_code ec;
    const fs::path &app0 = layout.app0, &image = layout.image;
    const bool had_app0 = fs::exists(app0, ec), had_image = fs::exists(image, ec);
    if ((!had_app0 && fs::exists(layout.app0_backup, ec)) || (!had_image && fs::exists(layout.image_backup, ec))) {
        return Failure(InstallStatus::kWriteFailed, "an interrupted installation left its backup next to " + Utf8(app0));
    }
    if (!RemoveOwnedTree(layout.app0_backup, ec) || !RemoveOwnedTree(layout.image_backup, ec)) {
        return Failure(InstallStatus::kWriteFailed, "cannot clear the previous backup");
    }
    if (had_app0 && !RenameWithRetry(app0, layout.app0_backup)) {
        return Failure(InstallStatus::kWriteFailed, "cannot move aside " + Utf8(app0));
    }
    if (!RenameWithRetry(layout.app0_stage, app0)) {
        if (had_app0) {
            RenameWithRetry(layout.app0_backup, app0);
        }
        return Failure(InstallStatus::kWriteFailed, "cannot activate " + Utf8(app0));
    }
    const auto restore_app0 = [&] {
        RenameWithRetry(app0, layout.app0_stage);
        if (had_app0) {
            RenameWithRetry(layout.app0_backup, app0);
        }
    };
    if (had_image && !RenameWithRetry(image, layout.image_backup)) {
        restore_app0();
        return Failure(InstallStatus::kWriteFailed, "cannot move aside " + Utf8(image));
    }
    if (image_guard && !RenameWithRetry(layout.image_stage, image)) {
        if (had_image) {
            RenameWithRetry(layout.image_backup, image);
        }
        restore_app0();
        return Failure(InstallStatus::kWriteFailed, "cannot activate " + Utf8(image));
    }
    app0_guard.Release();
    if (image_guard) {
        image_guard->Release();
    }
    RemoveOwnedTree(layout.app0_backup, ec);
    RemoveOwnedTree(layout.image_backup, ec);
    return {};
}

// Lays the files of `from` into `to` as links (copies across volumes); the installed game is not changed.
InstallResult LinkTree(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    std::vector<SourceFile> files;
    uint64_t total = 0;
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        if (IsLinkOrJunction(it->path())) {
            return Failure(InstallStatus::kOverlapping, Utf8(it->path()));
        }
        if (it->is_regular_file(ec)) {
            const uint64_t size = it->file_size(ec);
            files.push_back({it->path().lexically_relative(from), size});
            total += size;
        }
    }
    if (ec) {
        return Failure(InstallStatus::kReadFailed, "cannot list " + Utf8(from) + ": " + ec.message());
    }
    const InstallHooks no_progress;
    CopyContext copy{&no_progress, 0, total, false};
    for (const SourceFile& file : files) {
        fs::create_directories((to / file.relative).parent_path(), ec);
        if (ec) {
            return Failure(InstallStatus::kWriteFailed, "cannot create " + Utf8(to / file.relative.parent_path()));
        }
        std::string error;
        if (TransferFile(from / file.relative, to / file.relative, copy, error) == Transfer::kFailed) {
            return Failure(InstallStatus::kWriteFailed, "cannot copy " + Utf8(file.relative) + " (" + error + ")");
        }
        copy.done += file.size;
    }
    return {};
}

// The base's own patches (Controller prompts, Arachnophobia Safe Mode) are not carried into an update: its archives are
// put back to the originals here, and the saved settings patch the new build after the install.
InstallResult RevertStagedPatches(const fs::path& staged) {
    std::error_code ec;
    std::vector<fs::path> records;
    for (fs::recursive_directory_iterator it(staged, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().extension() == ".undo") {
            records.push_back(it->path());
        }
    }
    if (ec) {
        return Failure(InstallStatus::kReadFailed, "cannot list " + Utf8(staged) + ": " + ec.message());
    }
    for (const fs::path& record : records) {
        const fs::path archive = fs::path(record).replace_extension();
        if (!fs::exists(archive, ec)) {
            fs::remove(record, ec);
            continue;
        }
        if (const PatchResult reverted = RevertBlockPatch(archive); !reverted.ok) {
            return Failure(InstallStatus::kWriteFailed, "cannot restore the original " + reverted.detail);
        }
    }
    return {};
}

// Lays the files of an unpacked update over the staged game. A staged file is replaced, never written through: it may
// be a link into the installed game.
InstallResult OverlayUpdate(const fs::path& update, const fs::path& staged) {
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(update, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            files.push_back(it->path());
        }
    }
    if (ec) {
        return Failure(InstallStatus::kReadFailed, "cannot list " + Utf8(update) + ": " + ec.message());
    }
    for (const fs::path& from : files) {
        const fs::path to = staged / from.lexically_relative(update);
        fs::create_directories(to.parent_path(), ec);
        if (ec) {
            return Failure(InstallStatus::kWriteFailed, "cannot create " + Utf8(to.parent_path()));
        }
        fs::remove(to, ec);
        fs::rename(from, to, ec);
        if (ec) {
            return Failure(InstallStatus::kWriteFailed, "cannot place " + Utf8(to));
        }
    }
    return {};
}

// The build's regional archive of the staged game becomes the base's with the update's entries outside the language
// slots; the update's own archive is then consumed. The staged archive may be a link into the installed base, which is
// only read: the result is a file of its own.
InstallResult KeepBaseLanguages(const GameBuild& build, const fs::path& update, const fs::path& staged) {
    std::error_code ec;
    const fs::path update_archive = update / build.regional_archive, staged_archive = staged / build.regional_archive;
    if (!fs::exists(update_archive, ec)) {
        return {};
    }
    CpkArchive base;
    std::string error;
    if (!base.Open(staged_archive, &error)) {
        return Failure(InstallStatus::kIncomplete, std::string(build.regional_archive) + ": " + error);
    }
    const std::set<std::string> slots = LanguageSlotSuffixes(base, &build);
    const fs::path composed = WithSuffix(staged_archive, ".compose");
    const OverlayResult overlaid = OverlayArchive(staged_archive, update_archive,
                                                  [&](std::string_view path) { return InLanguageSlot(path, slots); }, composed);
    if (!overlaid.ok) {
        return Failure(overlaid.update_unreadable ? InstallStatus::kReadFailed : InstallStatus::kWriteFailed, overlaid.detail);
    }
    if (overlaid.wrote) {
        fs::remove(staged_archive, ec);
        fs::rename(composed, staged_archive, ec);
        if (ec) {
            fs::remove(composed, ec);
            return Failure(InstallStatus::kWriteFailed, "cannot place " + Utf8(staged_archive));
        }
    }
    fs::remove(update_archive, ec);
    return {};
}

bool IsArchive(const fs::path& file) {
    std::string extension = Utf8(file.extension());
    for (char& c : extension) c = char(std::tolower(static_cast<unsigned char>(c)));
    return extension == ".cpk";
}

// An update's archive that lacks entries of the base's archive at the same path holds only what the update changes: the
// staged game gets the base's archive with all of the update's entries laid over it, and the update's archive is
// consumed. A complete archive replaces the base's as a whole; one the reader cannot open fails the step.
InstallResult ComposePartialArchives(const fs::path& update, const fs::path& staged) {
    std::error_code ec;
    std::vector<fs::path> archives;
    for (fs::recursive_directory_iterator it(update, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && IsArchive(it->path())) {
            archives.push_back(it->path());
        }
    }
    if (ec) {
        return Failure(InstallStatus::kReadFailed, "cannot list " + Utf8(update) + ": " + ec.message());
    }
    for (const fs::path& update_archive : archives) {
        const fs::path staged_archive = staged / update_archive.lexically_relative(update);
        CpkArchive base, changes;
        if (!fs::is_regular_file(staged_archive, ec) || !base.Open(staged_archive)) {
            continue;
        }
        if (std::string error; !changes.Open(update_archive, &error)) {
            return Failure(InstallStatus::kReadFailed, "the update's " + Utf8(update_archive.filename()) + ": " + error);
        }
        if (std::all_of(base.entries().begin(), base.entries().end(),
                        [&](const CpkEntry& entry) { return changes.Find(entry.path) != nullptr; })) {
            continue;
        }
        const fs::path composed = WithSuffix(staged_archive, ".compose");
        const OverlayResult overlaid =
            OverlayArchive(staged_archive, update_archive, [](std::string_view) { return false; }, composed);
        if (!overlaid.ok) {
            return Failure(overlaid.update_unreadable ? InstallStatus::kReadFailed : InstallStatus::kWriteFailed,
                           overlaid.detail);
        }
        if (overlaid.wrote) {
            fs::remove(staged_archive, ec);
            fs::rename(composed, staged_archive, ec);
            if (ec) {
                fs::remove(composed, ec);
                return Failure(InstallStatus::kWriteFailed, "cannot place " + Utf8(staged_archive));
            }
        }
        fs::remove(update_archive, ec);
    }
    return {};
}

InstallStatus FromPackage(PackageResult::Code code) {
    switch (code) {
    case PackageResult::kOk: return InstallStatus::kInstalled;
    case PackageResult::kNotPackage: return InstallStatus::kNotPackage;
    case PackageResult::kUnsupported: return InstallStatus::kUnsupportedPackage;
    case PackageResult::kIncomplete: return InstallStatus::kIncomplete;
    case PackageResult::kReadFailed: return InstallStatus::kReadFailed;
    case PackageResult::kWriteFailed: return InstallStatus::kWriteFailed;
    case PackageResult::kCancelled: return InstallStatus::kCancelled;
    }
    return InstallStatus::kReadFailed;
}

// The build the launcher runs, when its files still pass the readiness check.
const GameBuild* ActiveValidBuild(const GameRoots& roots, std::span<const GameBuild> builds) {
    const GameBuild* active = LastPreparedBuild(roots, builds);
    if (!active) {
        return nullptr;
    }
    const GameCheck check = CheckGameFiles(BuildPaths(roots, *active), builds);
    return check.state == GameFileState::kValid && check.build == active ? active : nullptr;
}

// Makes a complete build the newest prepared one, which is how ActiveBuildPaths picks the active build. Only the small
// marker is written.
bool ActivatePrepared(const fs::path& app0) {
    if (IsLinkOrJunction(app0) || IsLinkOrJunction(app0 / kPreparedMarker)) {
        return false;
    }
    std::error_code ec;
    fs::last_write_time(app0 / kPreparedMarker, fs::file_time_type::clock::now(), ec);
    return !ec;
}

InstallProvenance InstalledProvenance(const fs::path& app0, const GameBuild& build) {
    if (PreparationScope(app0) != "full") {
        return InstallProvenance::kNone;
    }
    std::ifstream sfo_file(app0 / "sce_sys" / "param.sfo", std::ios::binary);
    if (!sfo_file) {
        return InstallProvenance::kNone;
    }
    const std::string sfo((std::istreambuf_iterator<char>(sfo_file)), std::istreambuf_iterator<char>());
    const PackageLayer& finished = FinishedLayer(build);
    if (SfoString(sfo, "TITLE_ID") != build.title_id || SfoString(sfo, "CONTENT_ID") != build.content_id ||
        SfoString(sfo, "APP_VER") != finished.app_ver || SfoString(sfo, "VERSION") != finished.sfo_version) {
        return InstallProvenance::kNone;
    }
    if (!IsUpdateBuild(build)) {
        return InstallProvenance::kBasePackage;
    }
    return SfoString(sfo, "CATEGORY") == "gd" ? InstallProvenance::kCompletePackage : InstallProvenance::kUpdateLayers;
}

bool RepairActive(const InstallHooks& hooks) {
    return hooks.replace_active && hooks.expected != PackageKind::kUpdate;
}

bool ReplacingCompletePackage(const GameRoots& roots, const InstallHooks& hooks, const GameBuild& build) {
    return hooks.expected == PackageKind::kUpdate && hooks.replace_complete_package &&
           InstalledProvenance(BuildPaths(roots, build).app0, build) == InstallProvenance::kCompletePackage;
}

std::optional<InstallResult> ReuseInstalledBuild(const GameRoots& roots, std::span<const GameBuild> builds,
                                                 const GameBuild& build, const InstallHooks& hooks) {
    if (ReplacingCompletePackage(roots, hooks, build)) {
        return std::nullopt;
    }
    if (ActiveValidBuild(roots, builds) == &build) {
        if (RepairActive(hooks)) {
            return std::nullopt;
        }
        return Failure(InstallStatus::kUpToDate, build.label);
    }
    const GamePaths target = BuildPaths(roots, build);
    const GameCheck prepared = CheckGameFiles(target, builds);
    if (prepared.state != GameFileState::kValid || prepared.build != &build) {
        return std::nullopt;
    }
    if (!ActivatePrepared(target.app0)) {
        return Failure(InstallStatus::kWriteFailed, "cannot activate " + Utf8(target.app0));
    }
    InstallResult result;
    result.status = InstallStatus::kActivated;
    result.build = &build;
    result.installed_complete_package = InstalledProvenance(target.app0, build) == InstallProvenance::kCompletePackage;
    return result;
}

std::optional<InstallResult> RefuseUpdateOfOtherTitle(const GameRoots& roots, const InstallHooks& hooks,
                                                      std::span<const GameBuild> builds, const GameBuild& update) {
    if (hooks.expected != PackageKind::kUpdate || !IsUpdateBuild(update)) {
        return std::nullopt;
    }
    const GameBuild* active = LastPreparedBuild(roots, builds);
    if (!active || std::string_view(active->title_id) == update.title_id) {
        return std::nullopt;
    }
    InstallResult result = Failure(InstallStatus::kUpdateForOtherTitle, std::string(update.label) + " is an update of " +
                                                                             update.title_id + ", the active game is " +
                                                                             active->label);
    result.update_title_id = update.title_id;
    result.installed_title_id = active->title_id;
    return result;
}

std::optional<InstallResult> RefuseOlderUpdate(const GameRoots& roots, const InstallHooks& hooks,
                                               std::span<const GameBuild> builds, const GameBuild& update) {
    if (hooks.expected != PackageKind::kUpdate || !IsUpdateBuild(update)) {
        return std::nullopt;
    }
    const GameBuild* active = LastPreparedBuild(roots, builds);
    if (!active || active == &update || std::string_view(active->title_id) != update.title_id || !IsUpdateBuild(*active) ||
        std::string_view(FinishedLayer(update).app_ver) >= FinishedLayer(*active).app_ver) {
        return std::nullopt;
    }
    InstallResult result = Failure(InstallStatus::kOlderUpdate,
                                   std::string(update.label) + " is older than the active " + active->label);
    result.installed_label = active->label;
    return result;
}

std::optional<InstallResult> RefuseUpdateOverCompletePackage(const GameRoots& roots, const InstallHooks& hooks,
                                                             std::span<const GameBuild> builds, const GameBuild& update) {
    if (hooks.expected != PackageKind::kUpdate || !IsUpdateBuild(update)) {
        return std::nullopt;
    }
    const GameBuild* active = LastPreparedBuild(roots, builds);
    const GamePaths own = BuildPaths(roots, update);
    if (InstalledProvenance(own.app0, update) == InstallProvenance::kCompletePackage) {
        if (hooks.replace_complete_package) {
            return std::nullopt;
        }
        InstallResult result;
        if (active == &update) {
            result = Failure(InstallStatus::kAlreadyContainsUpdate,
                             std::string(update.label) + " is the active complete package");
            result.contained_version = update.version;
        } else {
            const GameCheck check = CheckGameFiles(own, builds);
            if (check.state == GameFileState::kValid && check.build == &update) {
                return std::nullopt;
            }
            result = Failure(InstallStatus::kCompletePackageNeedsReplace,
                             Utf8(own.app0) + " holds a complete package that is not ready: " + check.detail);
        }
        result.installed_complete_package = true;
        result.installed_label = BuildDisplayName(update);
        result.build = &update;
        return result;
    }
    if (!active || std::string_view(active->title_id) != update.title_id ||
        InstalledProvenance(BuildPaths(roots, *active).app0, *active) != InstallProvenance::kCompletePackage ||
        std::string_view(FinishedLayer(update).app_ver) > FinishedLayer(*active).app_ver) {
        return std::nullopt;
    }
    InstallResult result = Failure(InstallStatus::kAlreadyContainsUpdate,
                                   std::string(update.label) + " is part of the complete package installed as " +
                                       active->label);
    result.contained_version = active->version;
    result.installed_label = BuildDisplayName(*active);
    return result;
}

std::optional<InstallResult> RefuseForAction(const GameRoots& roots, const InstallHooks& hooks,
                                             std::span<const GameBuild> builds, const GameBuild& build, bool update) {
    if (hooks.expected == PackageKind::kBase && update) {
        return Failure(InstallStatus::kExpectedBasePackage, std::string("update package for ") + build.label);
    }
    if (hooks.expected == PackageKind::kUpdate && !update) {
        return Failure(InstallStatus::kExpectedUpdatePackage, std::string("base package for ") + build.label);
    }
    if (std::optional<InstallResult> refused = RefuseUpdateOfOtherTitle(roots, hooks, builds, build)) {
        return refused;
    }
    if (std::optional<InstallResult> refused = RefuseUpdateOverCompletePackage(roots, hooks, builds, build)) {
        return refused;
    }
    return RefuseOlderUpdate(roots, hooks, builds, build);
}

// A package that names a supported build but carries another executable is diagnosed in place, before anything is
// unpacked; nothing is returned when the installation should go on.
std::optional<InstallResult> RejectForeignExecutable(Package& package, const GameCheck& identity) {
    const std::unique_ptr<GameSource> source = OpenPackageSource(package);
    if (!ExecutableDiffers(*source, *identity.build)) {
        return std::nullopt;
    }
    GameCheck check;
    check.state = GameFileState::kDifferentVersion;
    check.detail = "eboot.bin is not the supported build";
    check.build = identity.build;
    InstallResult result = UnsupportedOrFailure(check, *source, package.sfo());
    if (result.status != InstallStatus::kUnsupportedBuild) {
        return std::nullopt;
    }
    return result;
}

// A package that finishes its build by itself: the base package of a build without updates.
InstallResult InstallBasePackage(const fs::path& source, Package& package, const PackageResult& loaded, const Layout& layout,
                                 const InstallHooks& hooks, std::span<const GameBuild> builds, const GameBuild& build) {
    const auto phase = [&](const char* text) {
        if (hooks.phase) {
            hooks.phase(text);
        }
    };
    if (!IsReplaceable(layout.app0, kPreparedMarker) || !IsReplaceable(layout.image, "boot.bin")) {
        return Failure(InstallStatus::kForeignFolder, Utf8(layout.app0) + " or " + Utf8(layout.image));
    }
    if (!loaded.ok()) {
        return Failure(FromPackage(loaded.code), loaded.detail);
    }
    const uint64_t total = package.total_bytes();
    if (InstallResult prepared = PrepareStaging(layout, total); !prepared.ok()) {
        return prepared;
    }
    StagingGuard app0_guard(layout.app0_stage), image_guard(layout.image_stage);

    phase("Unpacking the game files...");
    if (const PackageResult extracted = package.Extract(layout.app0_stage, hooks.progress, hooks.file, hooks.extract);
        !extracted.ok()) {
        return Failure(FromPackage(extracted.code), extracted.detail);
    }
    if (!WriteMarker(layout.app0_stage, source, 0, package.file_count(), build, "full")) {
        return Failure(InstallStatus::kWriteFailed, "cannot write the preparation marker");
    }
    phase("Checking the game files...");
    const GameCheck unpacked = CheckGameTree(layout.app0_stage, builds);
    if (unpacked.state != GameFileState::kValid || unpacked.build != &build) {
        return UnsupportedOrFailure(unpacked, layout.app0_stage);
    }
    if (InstallResult activated = BuildAndActivate(layout, app0_guard, image_guard, hooks, builds, build, total);
        !activated.ok()) {
        return activated;
    }

    InstallResult result;
    result.bytes = total;
    result.files = package.file_count();
    result.build = &build;
    result.eboot_sha256 = unpacked.eboot_sha256;
    result.eboot_canonical_sha256 = unpacked.eboot_canonical_sha256;
    result.executable_match = unpacked.executable_match;
    result.executable_format = unpacked.executable_format;
    return result;
}

InstallResult FindUpdateBase(const GameRoots& roots, const GameBuild& build, std::span<const GameBuild> builds,
                             GamePaths& base) {
    const GameBuild* base_build = BaseBuildOf(build, builds);
    if (!base_build) {
        return Failure(InstallStatus::kWrongVersion, std::string("no base package for ") + build.label);
    }
    base = BuildPaths(roots, *base_build);
    if (IsLinkOrJunction(base.app0)) {
        return Failure(InstallStatus::kForeignFolder, Utf8(base.app0));
    }
    if (const GameCheck base_check = CheckGameTree(base.app0, builds);
        base_check.state != GameFileState::kValid || base_check.build != base_build) {
        return Failure(InstallStatus::kUpdateNeedsBase, base_check.detail);
    }
    return {};
}

InstallResult InstallLayeredUpdate(const fs::path& source, const fs::path& update_dir, const GamePaths& base,
                                   const Layout& layout, const InstallHooks& hooks, std::span<const GameBuild> builds,
                                   const GameBuild& build, uint64_t total, size_t file_count, size_t linked,
                                   StagingGuard& app0_guard, StagingGuard& image_guard) {
    const auto phase = [&](const char* text) {
        if (hooks.phase) hooks.phase(text);
    };
    std::vector<std::string> language_report;
    const auto report_languages = [&](const char* name, const fs::path& app0) {
        if (const std::string text = DescribeLanguageResources(app0, &build); !text.empty()) {
            language_report.push_back(name + (": " + text));
        }
    };
    report_languages("base", base.app0);
    report_languages("update", update_dir);
    phase("Copying the game files...");
    InstallResult staged = StageUpdate(base.app0, update_dir, layout.app0_stage, &build);
    if (!staged.ok()) {
        return staged;
    }
    report_languages("finished", layout.app0_stage);
    if (!WriteMarker(layout.app0_stage, source, linked, file_count - linked, build, "full")) {
        return Failure(InstallStatus::kWriteFailed, "cannot write the preparation marker");
    }
    phase("Checking the game files...");
    const GameCheck merged = CheckGameTree(layout.app0_stage, builds);
    if (merged.state != GameFileState::kValid || merged.build != &build) {
        return UnsupportedOrFailure(merged, layout.app0_stage);
    }
    if (InstallResult activated = BuildAndActivate(layout, app0_guard, image_guard, hooks, builds, build, total);
        !activated.ok()) {
        return activated;
    }

    InstallResult result;
    result.bytes = total;
    result.files = file_count;
    result.linked = linked;
    result.build = &build;
    result.eboot_sha256 = merged.eboot_sha256;
    result.eboot_canonical_sha256 = merged.eboot_canonical_sha256;
    result.executable_match = merged.executable_match;
    result.executable_format = merged.executable_format;
    result.language_report = std::move(language_report);
    return result;
}

InstallResult InstallUpdatePackage(const fs::path& source, Package& package, const PackageResult& loaded,
                                   const Layout& layout, const GameRoots& roots, const InstallHooks& hooks,
                                   std::span<const GameBuild> builds, const GameBuild& build) {
    GamePaths base;
    if (InstallResult checked = FindUpdateBase(roots, build, builds, base); !checked.ok()) {
        return checked;
    }
    if (!IsReplaceable(layout.app0, kPreparedMarker) || !IsReplaceable(layout.image, "boot.bin")) {
        return Failure(InstallStatus::kForeignFolder, Utf8(layout.app0) + " or " + Utf8(layout.image));
    }
    if (!loaded.ok()) {
        return Failure(FromPackage(loaded.code), loaded.detail);
    }
    if (InstallResult prepared = PrepareStaging(layout, 0); !prepared.ok()) {
        return prepared;
    }
    StagingGuard app0_guard(layout.app0_stage), image_guard(layout.image_stage);

    const fs::path update_dir = WithSuffix(layout.app0, ".install-update");
    std::error_code ec;
    if (IsLinkOrJunction(update_dir) || !RemoveOwnedTree(update_dir, ec)) {
        return Failure(InstallStatus::kWriteFailed, "cannot clear " + Utf8(update_dir));
    }
    StagingGuard update_guard(update_dir);
    if (hooks.phase) hooks.phase("Unpacking the update...");
    if (const PackageResult extracted = package.Extract(update_dir, hooks.progress, hooks.file, hooks.extract);
        !extracted.ok()) {
        return Failure(FromPackage(extracted.code), extracted.detail);
    }
    return InstallLayeredUpdate(source, update_dir, base, layout, hooks, builds, build, package.total_bytes(),
                                package.file_count(), 0, app0_guard, image_guard);
}

// The build's own two folders, directly in the roots and named after the build; nothing else is ever removed.
bool OwnedFolders(const GameRoots& roots, const GameBuild& build, const Layout& layout) {
    if (!SafeDestinationRoots(roots)) {
        return false;
    }
    const fs::path folder = PathFromUtf8(build.folder);
    if (folder.empty() || folder != folder.filename() || folder == "." || folder == ".." || HasProtectedSegment(folder)) {
        return false;
    }
    const auto owned = [&](const fs::path& dir, const fs::path& root) {
        return dir == Normal(root) / folder && !IsLinkOrJunction(root / folder);
    };
    return owned(layout.app0, roots.prepared) && owned(layout.image, roots.image);
}

bool RemoveAside(const fs::path& aside, std::string& detail) {
    std::error_code ec;
    if (!fs::exists(aside, ec)) {
        return true;
    }
    if (!RemoveOwnedTree(aside, ec)) {
        detail += (detail.empty() ? "" : "; ") + Utf8(aside) + " left for later: " + ec.message();
        return false;
    }
    return true;
}

inline constexpr char kRemovingSuffix[] = ".install-removing";

RemoveResult RemoveInstalledUpdate(const GameRoots& roots, const GameBuild& build, std::span<const GameBuild> builds) {
    RemoveResult result;
    const auto fail = [&](RemoveStatus status, std::string detail) {
        result.status = status;
        result.detail = std::move(detail);
        return result;
    };
    if (!BaseBuildOf(build, builds)) {
        return fail(RemoveStatus::kNotUpdate, std::string(build.label) + " is not an update");
    }
    const Layout layout(BuildPaths(roots, build));
    if (!OwnedFolders(roots, build, layout)) {
        return fail(RemoveStatus::kForeignFolder, Utf8(layout.app0) + " is not the update's own folder");
    }
    std::error_code ec;
    if (!fs::exists(layout.app0, ec) && !fs::exists(layout.image, ec)) {
        return fail(RemoveStatus::kNotInstalled, std::string(build.label) + " is not installed");
    }
    std::string sfo;
    {
        std::ifstream sfo_file(layout.app0 / "sce_sys" / "param.sfo", std::ios::binary);
        sfo.assign(std::istreambuf_iterator<char>(sfo_file), std::istreambuf_iterator<char>());
    }
    if (fs::exists(layout.app0, ec) && CheckSfoIdentity(sfo, builds).build != &build) {
        return fail(RemoveStatus::kForeignFolder, Utf8(layout.app0) + " does not hold " + build.label);
    }
    if (fs::exists(layout.app0, ec) && SfoString(sfo, "CATEGORY") == "gd") {
        return fail(RemoveStatus::kNotUpdate,
                    std::string(build.label) + " was installed from a complete package: no update to remove");
    }
    const fs::path app0_aside = WithSuffix(layout.app0, kRemovingSuffix);
    const fs::path image_aside = WithSuffix(layout.image, kRemovingSuffix);
    if (IsLinkOrJunction(app0_aside) || IsLinkOrJunction(image_aside)) {
        return fail(RemoveStatus::kForeignFolder, "A removal staging folder is a link. Check the managed game folders.");
    }
    RemoveAside(app0_aside, result.detail);
    RemoveAside(image_aside, result.detail);
    if (fs::exists(app0_aside, ec) || fs::exists(image_aside, ec)) {
        return fail(RemoveStatus::kInUse, "an earlier removal is still in use: " + result.detail);
    }
    if (fs::exists(layout.app0, ec) && !RenameWithRetry(layout.app0, app0_aside)) {
        return fail(RemoveStatus::kInUse, Utf8(layout.app0) + " is in use");
    }
    if (fs::exists(layout.image, ec) && !RenameWithRetry(layout.image, image_aside)) {
        if (fs::exists(app0_aside, ec)) {
            RenameWithRetry(app0_aside, layout.app0);
        }
        return fail(RemoveStatus::kInUse, Utf8(layout.image) + " is in use");
    }
    RemoveAside(app0_aside, result.detail);
    RemoveAside(image_aside, result.detail);
    result.status = RemoveStatus::kRemoved;
    return result;
}

std::vector<const GameBuild*> PreparedBuilds(const GameRoots& roots, std::span<const GameBuild> builds) {
    std::vector<const GameBuild*> prepared;
    for (const GameBuild& build : builds) {
        if (PreparationScope(BuildPaths(roots, build).app0) == "full") {
            prepared.push_back(&build);
        }
    }
    return prepared;
}

// Activate's steps, in order: app0 aside, stage to app0, image aside, image stage to image, backups removed.
bool RecoverActivation(const Layout& layout) {
    std::error_code ec;
    const auto exists = [&](const fs::path& path) { return fs::exists(path, ec); };
    bool restored = true;
    const bool fresh_install = !exists(layout.app0_backup);
    const bool swap_unfinished = exists(layout.image_stage) || (!exists(layout.image) && exists(layout.image_backup)) ||
                                 (!exists(layout.app0) && exists(layout.app0_backup));
    if (swap_unfinished) {
        if (exists(layout.app0_backup)) {
            if (exists(layout.app0)) {
                RemoveOwnedTree(layout.app0_stage, ec);
                restored = RenameWithRetry(layout.app0, layout.app0_stage);
            }
            restored = restored && RenameWithRetry(layout.app0_backup, layout.app0);
        }
        if (fresh_install && exists(layout.app0) && !exists(layout.image) && !exists(layout.image_backup) &&
            exists(layout.image_stage)) {
            restored = RenameWithRetry(layout.image_stage, layout.image);
        }
        if (restored && !exists(layout.image) && exists(layout.image_backup)) {
            restored = RenameWithRetry(layout.image_backup, layout.image);
        }
    }
    if (restored && exists(layout.app0) && exists(layout.image)) {
        RemoveOwnedTree(layout.app0_backup, ec);
        RemoveOwnedTree(layout.image_backup, ec);
    }
    if (restored) {
        for (const fs::path& leftover :
             {layout.app0_stage, layout.image_stage, WithSuffix(layout.app0, ".install-update")}) {
            RemoveOwnedTree(leftover, ec);
        }
    }
    for (const fs::path& left : {layout.app0_backup, layout.image_backup, layout.app0_stage, layout.image_stage}) {
        restored = restored && !exists(left);
    }
    return restored;
}

} // namespace

InstallResult StageUpdate(const fs::path& base_app0, const fs::path& update_dir, const fs::path& staged_app0,
                          const GameBuild* build) {
    if (InstallResult linked = LinkTree(base_app0, staged_app0); !linked.ok()) {
        return linked;
    }
    if (InstallResult reverted = RevertStagedPatches(staged_app0); !reverted.ok()) {
        return reverted;
    }
    if (build && build->keep_base_languages && build->regional_archive) {
        if (InstallResult kept = KeepBaseLanguages(*build, update_dir, staged_app0); !kept.ok()) {
            return kept;
        }
    }
    if (InstallResult composed = ComposePartialArchives(update_dir, staged_app0); !composed.ok()) {
        return composed;
    }
    return OverlayUpdate(update_dir, staged_app0);
}

namespace {
InstallResult InstallOpenedPackage(const fs::path& source, Package& package, const GameRoots& roots,
                                   const InstallHooks& hooks, std::span<const GameBuild> builds);
} // namespace

InstallResult InstallGame(const fs::path& source, const GameRoots& roots, const InstallHooks& hooks,
                          std::span<const GameBuild> builds) {
    if (!SafeDestinationRoots(roots)) {
        return Failure(InstallStatus::kForeignFolder, Utf8(roots.prepared) + " or " + Utf8(roots.image));
    }
    if (UnsafeSourcePath(source)) {
        return Failure(InstallStatus::kOverlapping, Utf8(source));
    }
    if (OverlapsAnyBuild(Normal(source), roots, builds)) {
        return Failure(InstallStatus::kOverlapping, Utf8(source));
    }
    const InstallLock lock(roots);
    if (!lock.held()) {
        return BusyFailure();
    }
    FinishInterruptedInstalls(roots, builds);
    std::error_code ec;
    InstallResult result = fs::is_directory(source, ec) ? InstallFromFolder(source, roots, hooks, builds)
                                                        : InstallFromPackage(source, roots, hooks, builds);
    if (result.ok() && result.build && SitesOnlySearched(*result.build)) {
        result.site_report = DescribeBuildSites(*OpenFolderSource(BuildPaths(roots, *result.build).app0), result.build->label);
    }
    return result;
}

InstallResult InstallFromPackage(const fs::path& package_file, const GameRoots& roots, const InstallHooks& hooks,
                                 std::span<const GameBuild> builds) {
    const auto phase = [&](const char* text) {
        if (hooks.phase) {
            hooks.phase(text);
        }
    };
    phase("Checking the package...");
    if (!SafeDestinationRoots(roots)) {
        return Failure(InstallStatus::kForeignFolder, Utf8(roots.prepared) + " or " + Utf8(roots.image));
    }
    if (UnsafeSourcePath(package_file)) {
        return Failure(InstallStatus::kOverlapping, Utf8(package_file));
    }
    const fs::path source = Normal(package_file);
    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) {
        return Failure(InstallStatus::kNotPackage, Utf8(source));
    }
    if (OverlapsAnyBuild(source, roots, builds)) {
        return Failure(InstallStatus::kOverlapping, Utf8(source));
    }
    Package package;
    if (const PackageResult opened = package.Open(source); !opened.ok()) {
        return Failure(FromPackage(opened.code), opened.detail);
    }
    return InstallOpenedPackage(source, package, roots, hooks, builds);
}

namespace {
InstallResult InstallOpenedPackage(const fs::path& source, Package& package, const GameRoots& roots,
                                   const InstallHooks& hooks, std::span<const GameBuild> builds) {
    const GameCheck identity = CheckPackageIdentity(package.sfo(), builds);
    if (identity.state != GameFileState::kValid) {
        if (identity.state == GameFileState::kDifferentVersion && package.LoadFiles().ok()) {
            return UnsupportedOrFailure(identity, *OpenPackageSource(package), package.sfo());
        }
        return Failure(FromCheck(identity), identity.detail);
    }
    const GameBuild& build = *identity.build;
    if (std::optional<InstallResult> refused = RefuseForAction(roots, hooks, builds, build, identity.layer > 0)) {
        return *refused;
    }
    const Layout layout(BuildPaths(roots, build));
    if (!OwnedFolders(roots, build, layout)) {
        return Failure(InstallStatus::kForeignFolder, Utf8(layout.app0) + " or " + Utf8(layout.image));
    }
    if (std::optional<InstallResult> reused = ReuseInstalledBuild(roots, builds, build, hooks)) {
        return *reused;
    }
    const PackageResult loaded = package.LoadFiles();
    if (loaded.ok()) {
        if (std::optional<InstallResult> foreign = RejectForeignExecutable(package, identity)) {
            return *foreign;
        }
    }
    if (identity.layer > 0) {
        return InstallUpdatePackage(source, package, loaded, layout, roots, hooks, builds, build);
    }
    return InstallBasePackage(source, package, loaded, layout, hooks, builds, build);
}
} // namespace

InstallResult RestorePatchedArchives(const fs::path& app0) {
    return RevertStagedPatches(app0);
}

#ifndef _WIN32
InstallResult InstallPackageDescriptor(int fd, const std::string& name, const GameRoots& roots, const InstallHooks& hooks,
                                       std::span<const GameBuild> builds) {
    if (hooks.phase) {
        hooks.phase("Checking the package...");
    }
    if (!SafeDestinationRoots(roots)) {
        return Failure(InstallStatus::kForeignFolder, Utf8(roots.prepared) + " or " + Utf8(roots.image));
    }
    const InstallLock lock(roots);
    if (!lock.held()) {
        return BusyFailure();
    }
    FinishInterruptedInstalls(roots, builds);
    Package package;
    if (const PackageResult opened = package.OpenDescriptor(fd, name); !opened.ok()) {
        return Failure(FromPackage(opened.code), opened.detail);
    }
    InstallResult result = InstallOpenedPackage(PathFromUtf8(name), package, roots, hooks, builds);
    if (result.ok() && result.build && SitesOnlySearched(*result.build)) {
        result.site_report = DescribeBuildSites(*OpenFolderSource(BuildPaths(roots, *result.build).app0), result.build->label);
    }
    return result;
}
#endif

InstallResult InstallFromFolder(const fs::path& source_dir, const GameRoots& roots, const InstallHooks& hooks,
                                std::span<const GameBuild> builds) {
    const auto phase = [&](const char* text) {
        if (hooks.phase) {
            hooks.phase(text);
        }
    };
    std::error_code ec;
    phase("Checking the game folder...");
    if (!SafeDestinationRoots(roots)) {
        return Failure(InstallStatus::kForeignFolder, Utf8(roots.prepared) + " or " + Utf8(roots.image));
    }
    if (UnsafeSourcePath(source_dir)) {
        return Failure(InstallStatus::kOverlapping, Utf8(source_dir));
    }
    const fs::path source = Normal(source_dir);
    if (!fs::is_regular_file(source / "eboot.bin", ec) || !fs::is_regular_file(source / "sce_sys" / "param.sfo", ec)) {
        return Failure(InstallStatus::kNotGameFolder, Utf8(source));
    }
    if (OverlapsAnyBuild(source, roots, builds)) {
        return Failure(InstallStatus::kOverlapping, Utf8(source));
    }
    if (IsLinkOrJunction(source / "eboot.bin") || IsLinkOrJunction(source / "sce_sys") ||
        IsLinkOrJunction(source / "sce_sys" / "param.sfo")) {
        return Failure(InstallStatus::kOverlapping, Utf8(source));
    }
    std::string category;
    const GameCheck check = CheckInstallFolder(source, builds, hooks.expected != PackageKind::kAny, category);
    const bool update_folder = hooks.expected != PackageKind::kAny && category == "gp";
    if (check.state != GameFileState::kValid) {
        return UnsupportedOrFailure(check, source);
    }
    const GameBuild& build = *check.build;
    const bool complete_source = IsUpdateBuild(build) && category == "gd";
    if (std::optional<InstallResult> refused = RefuseForAction(roots, hooks, builds, build, update_folder)) {
        refused->complete_package = complete_source;
        return *refused;
    }
    const Layout layout(BuildPaths(roots, build));
    if (!OwnedFolders(roots, build, layout)) {
        return Failure(InstallStatus::kForeignFolder, Utf8(layout.app0) + " or " + Utf8(layout.image));
    }
    if (std::optional<InstallResult> reused = ReuseInstalledBuild(roots, builds, build, hooks)) {
        return *reused;
    }
    if (!IsReplaceable(layout.app0, kPreparedMarker) || !IsReplaceable(layout.image, "boot.bin")) {
        return Failure(InstallStatus::kForeignFolder, Utf8(layout.app0) + " or " + Utf8(layout.image));
    }

    GamePaths base;
    if (update_folder) {
        if (InstallResult checked = FindUpdateBase(roots, build, builds, base); !checked.ok()) {
            return checked;
        }
    }
    std::vector<SourceFile> files;
    uint64_t total = 0;
    for (fs::recursive_directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec)) {
        const bool linked_path = IsLinkOrJunction(it->path());
        if (update_folder && linked_path) {
            return Failure(InstallStatus::kOverlapping, Utf8(it->path()));
        }
        if (linked_path || IsSkipped(it->path().filename())) {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (it->is_regular_file(ec)) {
            const uint64_t size = it->file_size(ec);
            files.push_back({it->path().lexically_relative(source), size});
            total += size;
        }
    }
    if (ec) {
        return Failure(InstallStatus::kReadFailed, "cannot list " + Utf8(source) + ": " + ec.message());
    }

    // The same drive gets hard links, which need no space.
    if (InstallResult prepared = PrepareStaging(layout, SameVolume(source, layout.app0) ? 0 : total);
        !prepared.ok()) {
        return prepared;
    }
    StagingGuard app0_guard(layout.app0_stage), image_guard(layout.image_stage);

    const fs::path update_dir = WithSuffix(layout.app0, ".install-update");
    const fs::path& destination = update_folder ? update_dir : layout.app0_stage;
    std::optional<StagingGuard> update_guard;
    if (update_folder) {
        if (IsLinkOrJunction(update_dir) || !RemoveOwnedTree(update_dir, ec)) {
            return Failure(InstallStatus::kWriteFailed, "cannot clear " + Utf8(update_dir));
        }
        update_guard.emplace(update_dir);
    }

    phase("Copying the game files...");
    CopyContext copy{&hooks, 0, total, false};
    size_t linked = 0;
    for (const SourceFile& file : files) {
        const fs::path from = source / file.relative, to = destination / file.relative;
        if (hooks.file) {
            hooks.file(Utf8(file.relative));
        }
        fs::create_directories(to.parent_path(), ec);
        if (ec) {
            return Failure(InstallStatus::kWriteFailed, "cannot create " + Utf8(to.parent_path()) + ": " + ec.message());
        }
        std::string error;
        switch (TransferFile(from, to, copy, error)) {
        case Transfer::kLinked: ++linked; break;
        case Transfer::kCopied: break;
        case Transfer::kCancelled: return Failure(InstallStatus::kCancelled);
        case Transfer::kFailed:
            return Failure(InstallStatus::kWriteFailed, "cannot copy " + Utf8(file.relative) + " (" + error + ")");
        }
        copy.done += file.size;
        if (hooks.progress && !hooks.progress(copy.done, total)) {
            return Failure(InstallStatus::kCancelled);
        }
    }
    if (update_folder) {
        return InstallLayeredUpdate(source, update_dir, base, layout, hooks, builds, build, total, files.size(), linked,
                                    app0_guard, image_guard);
    }
    if (!WriteMarker(layout.app0_stage, source, linked, files.size() - linked, build, "full")) {
        return Failure(InstallStatus::kWriteFailed, "cannot write the preparation marker");
    }
    if (InstallResult activated = BuildAndActivate(layout, app0_guard, image_guard, hooks, builds, build, total);
        !activated.ok()) {
        return activated;
    }

    InstallResult result;
    result.bytes = total;
    result.files = files.size();
    result.linked = linked;
    result.build = &build;
    result.complete_package = complete_source;
    result.eboot_sha256 = check.eboot_sha256;
    result.eboot_canonical_sha256 = check.eboot_canonical_sha256;
    result.executable_match = check.executable_match;
    result.executable_format = check.executable_format;
    return result;
}

InstallMessage DescribeInstall(InstallStatus status) {
    switch (status) {
    case InstallStatus::kInstalled:
        return {Tr("Game installed"), Tr("Dragon's Crown Pro is ready to play.")};
    case InstallStatus::kCancelled:
        return {Tr("Installation cancelled"), Tr("The installed game was not changed.")};
    case InstallStatus::kNotPackage:
        return {Tr("Not a PS4 package"), Tr("Select the Dragon's Crown Pro .pkg file.")};
    case InstallStatus::kUnsupportedPackage:
        return {Tr("This package cannot be unpacked"),
                Tr("It is encrypted for a PS4 console. Select a decrypted (fake) PKG of the game.")};
    case InstallStatus::kNotGameFolder:
        return {Tr("Not a game folder"),
                Tr("Select the folder that contains eboot.bin, sce_module and sce_sys.")};
    case InstallStatus::kWrongGame:
        return {Tr("Wrong game"), Tr("This is not Dragon's Crown Pro.")};
    case InstallStatus::kWrongVersion:
        return {Tr("Different version of Dragon's Crown Pro"),
                Tr("This port supports ") + SupportedBuildsText() + "."};
    case InstallStatus::kIncomplete:
        return {Tr("Game files missing"),
                Tr("The package or folder is incomplete or some of the game's files are missing. Copy or download it again.")};
    case InstallStatus::kReadFailed:
        return {Tr("Could not read the game files"),
                Tr("The package or folder could not be read or is damaged. Check it, then try again.")};
    case InstallStatus::kOverlapping:
        return {Tr("Choose another source"),
                Tr("Select your game package or extracted game folder, not something inside the port's own game folder.")};
    case InstallStatus::kForeignFolder:
        return {Tr("Could not install the game"),
                Tr("The port's game folder holds other files. Move them out and try again.")};
    case InstallStatus::kNoSpace:
        return {Tr("Not enough free space"),
                Tr("The game needs about 6 GB. Free up disk space and try again.")};
    case InstallStatus::kWriteFailed:
        return {Tr("Could not install the game"), Tr("The game files could not be written next to the port.")};
    case InstallStatus::kPrepareFailed:
        return {Tr("Could not prepare the game"),
                Tr("The game's code could not be prepared. The log has the details.")};
    case InstallStatus::kUpdateNeedsBase:
        return {Tr("Base game required"),
                Tr("This package is an update. Install the 1.00 base package of the same game first (CUSA10454 1.00 "
                   "USA, CUSA07001 1.00 Japan or CUSA10209 1.00 Asia/Hong Kong), then install the update.")};
    case InstallStatus::kActivated:
        return {Tr("Game activated"), Tr("The selected build is now the active game.")};
    case InstallStatus::kUpToDate:
        return {Tr("Already up to date"), Tr("This version is already the active game.")};
    case InstallStatus::kUnsupportedBuild:
        return {Tr("Dragon's Crown Pro version not supported yet"),
                Tr("Diagnostic information was written to the latest log. Please share the latest log when reporting "
                   "this version on GitHub.")};
    case InstallStatus::kOlderUpdate:
        return {Tr("A newer update is installed"),
                Tr("This update is older than the installed one. Remove the installed update first to go back.")};
    case InstallStatus::kAlreadyContainsUpdate:
        return {Tr("This game already contains this update"),
                Tr("It was installed from a complete package that includes the update, so there is nothing to apply. "
                   "Nothing was changed.")};
    case InstallStatus::kCompletePackageNeedsReplace:
        return {Tr("The installed complete package is not ready"),
                Tr("This version's folder holds a complete package that does not pass the check. Nothing was changed. "
                   "Use Replace with update on the Play page to lay this update over the base game instead.")};
    case InstallStatus::kExpectedUpdatePackage:
        return {Tr("This is the base game package"),
                Tr("Install update needs an update package. Use Install game for the base game.")};
    case InstallStatus::kExpectedBasePackage:
        return {Tr("This is an update package"),
                Tr("Install game needs the base game. Use Install update for an update package.")};
    case InstallStatus::kUpdateForOtherTitle:
        return {Tr("Update for another game version"),
                Tr("Install the matching game version before applying this update.")};
    case InstallStatus::kBusy:
        return {Tr("Another installation is running"),
                Tr("Another window or setup is changing the game files. Wait for it to finish, then try again.")};
    }
    return {Tr("Could not install the game"), Tr("An unexpected error occurred.")};
}

std::vector<InstalledUpdate> InstalledUpdatesOf(const GameRoots& roots, std::string_view title_id,
                                                std::span<const GameBuild> builds) {
    std::vector<InstalledUpdate> updates;
    for (const GameBuild* build : PreparedBuilds(roots, builds)) {
        if (title_id == build->title_id &&
            InstalledProvenance(BuildPaths(roots, *build).app0, *build) == InstallProvenance::kUpdateLayers) {
            updates.push_back({build, InstallProvenance::kUpdateLayers});
        }
    }
    return updates;
}

RemoveAllResult RemoveInstalledUpdatesOf(const GameRoots& roots, std::string_view title_id,
                                         std::span<const GameBuild> builds) {
    RemoveAllResult result;
    const InstallLock lock(roots);
    if (!lock.held()) {
        result.failed = 1;
        result.detail = lock.unsafe() ? "the managed game folders are not safe to change" : "another installation change is running";
        return result;
    }
    if (!InstalledUpdatesOf(roots, title_id, builds).empty()) {
        const auto base = std::find_if(builds.begin(), builds.end(), [&](const GameBuild& build) {
            return !IsUpdateBuild(build) && title_id == build.title_id;
        });
        const GameCheck check = base == builds.end() ? GameCheck{} : CheckGameFiles(BuildPaths(roots, *base), builds);
        if (base == builds.end() || check.state != GameFileState::kValid || check.build != &*base) {
            result.base_missing = true;
            result.detail = "the base of " + std::string(title_id) + " is not ready: " + check.detail;
            return result;
        }
    }
    for (const GameBuild& build : builds) {
        if (!IsUpdateBuild(build) || title_id != build.title_id ||
            InstalledProvenance(BuildPaths(roots, build).app0, build) == InstallProvenance::kCompletePackage) {
            continue;
        }
        const RemoveResult removed = RemoveInstalledUpdate(roots, build, builds);
        if (removed.status == RemoveStatus::kRemoved) {
            ++result.removed;
        } else if (removed.status != RemoveStatus::kNotInstalled) {
            ++result.failed;
        }
        if (!removed.detail.empty() && removed.status != RemoveStatus::kNotInstalled) {
            result.detail += (result.detail.empty() ? "" : "; ") + removed.detail;
        }
    }
    for (const GameBuild& build : builds) {
        if (IsUpdateBuild(build) || title_id != build.title_id) {
            continue;
        }
        const fs::path base_app0 = BuildPaths(roots, build).app0;
        if (result.removed > 0 && PreparationScope(base_app0) == "full") {
            ActivatePrepared(base_app0);
        }
        result.base_selected = LastPreparedBuild(roots, builds) == &build;
    }
    return result;
}

bool FinishInterruptedRemovals(const GameRoots& roots, std::span<const GameBuild> builds) {
    const InstallLock lock(roots);
    if (!lock.held()) {
        return lock.unsafe();
    }
    bool clean = true;
    std::string detail;
    for (const GameBuild& build : builds) {
        const Layout layout(BuildPaths(roots, build));
        if (!OwnedFolders(roots, build, layout)) {
            continue;
        }
        clean = RemoveAside(WithSuffix(layout.app0, kRemovingSuffix), detail) && clean;
        clean = RemoveAside(WithSuffix(layout.image, kRemovingSuffix), detail) && clean;
    }
    return clean;
}

const GameBuild* SelectFallbackBuild(const GameRoots& roots, const GameBuild& removed, std::span<const GameBuild> builds,
                                    bool verify_files) {
    const auto is_ready = [&](const GameBuild& candidate) {
        if (&candidate == &removed) {
            return false;
        }
        const Layout layout(BuildPaths(roots, candidate));
        if (!OwnedFolders(roots, candidate, layout)) {
            return false;
        }
        if (!verify_files) {
            std::error_code ec;
            return PreparationScope(layout.app0) == "full" &&
                   InstalledProvenance(layout.app0, candidate) != InstallProvenance::kNone &&
                   fs::is_regular_file(layout.image / "boot.bin", ec);
        }
        const GameCheck check = CheckGameFiles(BuildPaths(roots, candidate), builds, true);
        return check.state == GameFileState::kValid && check.build == &candidate;
    };
    if (IsUpdateBuild(removed)) {
        if (const GameBuild* base = BaseBuildOf(removed, builds); base && is_ready(*base)) {
            return base;
        }
    }
    for (const GameBuild& candidate : builds) {
        if (std::string_view(candidate.title_id) == removed.title_id && is_ready(candidate)) {
            return &candidate;
        }
    }
    for (const GameBuild& candidate : builds) {
        if (is_ready(candidate)) {
            return &candidate;
        }
    }
    return nullptr;
}

RemoveBuildResult RemoveInstalledBuild(const GameRoots& roots, const GameBuild& build, std::span<const GameBuild> builds) {
    RemoveBuildResult result;
    const auto fail = [&](RemoveStatus status, std::string detail) {
        result.status = status;
        result.detail = std::move(detail);
        return result;
    };
    const Layout layout(BuildPaths(roots, build));
    if (!OwnedFolders(roots, build, layout)) {
        return fail(RemoveStatus::kForeignFolder, Utf8(layout.app0) + " is not the build's own folder");
    }
    const InstallLock lock(roots);
    if (!lock.held()) {
        return fail(RemoveStatus::kInUse, "another installation change is running");
    }
    std::error_code ec;
    if (!fs::exists(layout.app0, ec) && !fs::exists(layout.image, ec)) {
        return fail(RemoveStatus::kNotInstalled, std::string(build.label) + " is not installed");
    }
    if (fs::exists(layout.app0, ec)) {
        if (IsLinkOrJunction(layout.app0 / "sce_sys") || IsLinkOrJunction(layout.app0 / "sce_sys" / "param.sfo") ||
            IsLinkOrJunction(layout.app0 / kPreparedMarker)) {
            return fail(RemoveStatus::kForeignFolder, Utf8(layout.app0) + " contains linked game metadata");
        }
        std::string sfo;
        std::ifstream sfo_file(layout.app0 / "sce_sys" / "param.sfo", std::ios::binary);
        sfo.assign(std::istreambuf_iterator<char>(sfo_file), std::istreambuf_iterator<char>());
        if (CheckSfoIdentity(sfo, builds).build != &build) {
            return fail(RemoveStatus::kForeignFolder, Utf8(layout.app0) + " does not hold " + build.label);
        }
    }
    if (!IsUpdateBuild(build)) {
        const std::vector<InstalledUpdate> dependents = InstalledUpdatesOf(roots, build.title_id, builds);
        if (!dependents.empty()) {
            std::string names;
            for (const InstalledUpdate& dep : dependents) {
                names += (names.empty() ? "" : ", ") + BuildDisplayName(*dep.build);
            }
            return fail(RemoveStatus::kHasDependentUpdates,
                        BuildDisplayName(build) + " is required by installed update(s): " + names +
                            ". Remove the update(s) first.");
        }
    }
    const bool was_active = LastPreparedBuild(roots, builds) == &build;
    const GameBuild* fallback = was_active ? SelectFallbackBuild(roots, build, builds) : nullptr;
    const fs::path app0_aside = WithSuffix(layout.app0, kRemovingSuffix);
    const fs::path image_aside = WithSuffix(layout.image, kRemovingSuffix);
    if (IsLinkOrJunction(app0_aside) || IsLinkOrJunction(image_aside)) {
        return fail(RemoveStatus::kForeignFolder, "A removal staging folder is a link. Check the managed game folders.");
    }
    RemoveAside(app0_aside, result.detail);
    RemoveAside(image_aside, result.detail);
    if (fs::exists(app0_aside, ec) || fs::exists(image_aside, ec)) {
        return fail(RemoveStatus::kInUse, "an earlier removal is still in use: " + result.detail);
    }
    const bool had_app0 = fs::exists(layout.app0, ec), had_image = fs::exists(layout.image, ec);
    if (had_app0 && !RenameWithRetry(layout.app0, app0_aside)) {
        return fail(RemoveStatus::kInUse, Utf8(layout.app0) + " is in use");
    }
    if (had_image && !RenameWithRetry(layout.image, image_aside)) {
        const bool restored = !had_app0 || RenameWithRetry(app0_aside, layout.app0);
        return fail(RemoveStatus::kInUse, Utf8(layout.image) + " is in use" +
                                             (restored ? "" : ". Could not restore " + Utf8(layout.app0)));
    }
    if (fallback && !ActivatePrepared(BuildPaths(roots, *fallback).app0)) {
        const bool app0_restored = !had_app0 || RenameWithRetry(app0_aside, layout.app0);
        const bool image_restored = !had_image || RenameWithRetry(image_aside, layout.image);
        return fail(RemoveStatus::kInUse, std::string("Could not activate ") + fallback->label +
                                             (app0_restored && image_restored ? "" : ". Could not restore all files"));
    }
    RemoveAside(app0_aside, result.detail);
    RemoveAside(image_aside, result.detail);
    result.status = RemoveStatus::kRemoved;
    result.was_active = was_active;
    result.fallback_build = fallback;
    return result;
}

bool FinishInterruptedInstalls(const GameRoots& roots, std::span<const GameBuild> builds) {
    const InstallLock lock(roots);
    if (!lock.held()) {
        return lock.unsafe();
    }
    bool clean = true;
    for (const GameBuild& build : builds) {
        const Layout layout(BuildPaths(roots, build));
        if (OwnedFolders(roots, build, layout)) {
            clean = RecoverActivation(layout) && clean;
        }
    }
    return clean;
}

std::vector<InstalledBuild> InstalledBuilds(const GameRoots& roots, std::span<const GameBuild> builds) {
    std::vector<InstalledBuild> installed;
    const GameBuild* active = LastPreparedBuild(roots, builds);
    for (const GameBuild* build : PreparedBuilds(roots, builds)) {
        const GamePaths paths = BuildPaths(roots, *build);
        const InstallProvenance provenance = InstalledProvenance(paths.app0, *build);
        if (provenance == InstallProvenance::kNone) {
            continue;
        }
        std::error_code ec;
        installed.push_back({build, provenance, build == active, fs::is_regular_file(paths.image_dir / "boot.bin", ec)});
    }
    return installed;
}

InstallResult ActivateInstalledBuild(const GameRoots& roots, const GameBuild& build,
                                     std::span<const GameBuild> builds) {
    const Layout layout(BuildPaths(roots, build));
    if (!OwnedFolders(roots, build, layout)) {
        return Failure(InstallStatus::kForeignFolder, Utf8(layout.app0) + " is not the build's own folder");
    }
    const InstallLock lock(roots);
    if (!lock.held()) {
        return BusyFailure();
    }
    if (std::optional<InstallResult> reused = ReuseInstalledBuild(roots, builds, build, InstallHooks{})) {
        reused->build = &build;
        return *reused;
    }
    const GameCheck check = CheckGameFiles(BuildPaths(roots, build), builds);
    return Failure(check.state == GameFileState::kReadError ? InstallStatus::kReadFailed : InstallStatus::kIncomplete,
                   std::string(build.label) + " is not ready: " + check.detail);
}

bool RefusedPackageKind(InstallStatus status) {
    return status == InstallStatus::kExpectedBasePackage || status == InstallStatus::kExpectedUpdatePackage;
}

} // namespace dcp
