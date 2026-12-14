// Game installation tests: package gates, complete packages, interrupted recovery, version switching, update removal,
// path safety and headless authorization.
// Run: dcp-game-install-tests

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "game_files.h"
#include "game_install.h"
#include "game_install_ui.h"
#include "localization/ui_text.h"

#include <imgui.h>
#include <imgui_internal.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include "headless.h"
#include "install_lock.h"
#include "install_source.h"
#include "updater/update_paths.h"
#include "utf8.h"

namespace fs = std::filesystem;

namespace dcp {
namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
    do {                                                            \
        ++g_checks;                                                 \
        if (!(cond)) {                                              \
            ++g_failures;                                           \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                           \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

void SetEnvVar(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

class TempDir {
public:
    TempDir() {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        std::error_code ec;
        const fs::path raw = fs::temp_directory_path(ec);
        if (ec || raw.empty()) {
            throw std::runtime_error("Cannot resolve temporary directory.");
        }
        const fs::path canon = fs::canonical(raw, ec);
        parent_ = canon.lexically_normal();
        if (ec || !parent_.is_absolute() || parent_ == parent_.root_path() ||
            trg::update::PathIsWithin(parent_, DCP_SOURCE_DIR) ||
            std::any_of(parent_.begin(), parent_.end(), [](const auto& part) {
                return part == ".git" || part == ".claude";
            })) {
            throw std::runtime_error("Game install tests need a temporary directory outside the repository.");
        }
        path = (parent_ / ("dcp-game-install-tests-" + std::to_string(now))).lexically_normal();
        if (!fs::create_directory(path)) {
            throw std::runtime_error("Cannot create a unique game install test directory.");
        }
    }

    ~TempDir() {
        std::error_code ec;
        const fs::path resolved = fs::weakly_canonical(path, ec).lexically_normal();
        if (path.parent_path() != parent_ || !Utf8(path.filename()).starts_with("dcp-game-install-tests-") ||
            ec || resolved != path) {
            std::fputs("Unexpected game install test directory. Cleanup stopped.\n", stderr);
            std::abort();
        }
        fs::remove_all(path, ec);
        if (ec) {
            std::fprintf(stderr, "Cannot clean game install test directory: %s\n", Utf8(path).c_str());
            std::abort();
        }
    }

    fs::path path;

private:
    fs::path parent_;
};

void WriteAll(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("Cannot write " + Utf8(path));
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string MakeSfo(const std::vector<std::pair<std::string, std::string>>& items) {
    std::string keys, values, entries;
    const auto le16 = [](std::string& out, unsigned v) {
        out += static_cast<char>(v & 255u);
        out += static_cast<char>((v >> 8) & 255u);
    };
    const auto le32 = [](std::string& out, unsigned v) {
        for (int i = 0; i < 4; ++i) {
            out += static_cast<char>((v >> (8 * i)) & 255u);
        }
    };
    for (const auto& [key, value] : items) {
        le16(entries, static_cast<unsigned>(keys.size()));
        le16(entries, 0x0204);
        le32(entries, static_cast<unsigned>(value.size() + 1));
        le32(entries, static_cast<unsigned>(value.size() + 1));
        le32(entries, static_cast<unsigned>(values.size()));
        keys += key + '\0';
        values += value + '\0';
    }
    while (keys.size() % 4 != 0) {
        keys += '\0';
    }
    std::string sfo(1, '\0');
    sfo += "PSF";
    le32(sfo, 0x101);
    le32(sfo, static_cast<unsigned>(20 + entries.size()));
    le32(sfo, static_cast<unsigned>(20 + entries.size() + keys.size()));
    le32(sfo, static_cast<unsigned>(items.size()));
    return sfo + entries + keys + values;
}

std::string PackageSfo(const GameBuild& build, const char* app_ver, const char* version, const char* category) {
    return MakeSfo({{"TITLE", "Dragon's Crown Pro"},
                    {"TITLE_ID", build.title_id},
                    {"CONTENT_ID", build.content_id},
                    {"APP_VER", app_ver},
                    {"VERSION", version},
                    {"CATEGORY", category}});
}

std::string MakePackage(const std::string& sfo) {
    std::string pkg(0x1020, '\0');
    const auto be = [&](size_t at, uint64_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            pkg[at + i] = static_cast<char>((value >> (8 * (bytes - 1 - i))) & 0xFFu);
        }
    };
    be(0x00, 0x7F434E54, 4);
    be(0x10, 1, 4);
    be(0x18, 0x1000, 4);
    be(0x1000, 0x1000, 4);
    be(0x1010, 0x1020, 4);
    be(0x1014, sfo.size(), 4);
    pkg += sfo;
    be(0x430, pkg.size(), 8);
    return pkg;
}

struct SyntheticEnv {
    TempDir temp;
    GameRoots roots;
    std::vector<GameBuild> builds;
    std::vector<std::string> shas;
    fs::path save_file;
    fs::path settings_file;

    SyntheticEnv() {
        roots.prepared = temp.path / "prepared";
        roots.image = temp.path / "image";
        fs::create_directories(roots.prepared);
        fs::create_directories(roots.image);
        save_file = temp.path / "user" / "savedata" / "SAVE0.DAT";
        settings_file = temp.path / "user" / "dcp.ini";
        WriteAll(save_file, "player-save-bytes");
        WriteAll(settings_file, "language=english\n");

        const auto supported = SupportedBuilds();
        builds.assign(supported.begin(), supported.end());
        shas.resize(builds.size());
        for (size_t i = 0; i < builds.size(); ++i) {
            const fs::path scratch = temp.path / ("eboot_" + std::to_string(i) + ".bin");
            WriteAll(scratch, std::string("synthetic-eboot-") + builds[i].folder);
            shas[i] = Sha256Hex(scratch);
            builds[i].eboot_sha256 = shas[i].c_str();
            builds[i].eboot_canonical_sha256 = nullptr;
            fs::remove(scratch);
        }
    }

    const GameBuild& Build(size_t index) const { return builds[index]; }

    void InstallSynthetic(size_t index, const char* category, bool with_image = true, int time_offset_seconds = 0) {
        const GameBuild& build = builds[index];
        const GamePaths paths = BuildPaths(roots, build);
        WriteAll(paths.app0 / "eboot.bin", std::string("synthetic-eboot-") + build.folder);
        for (const char* name : {"sce_discmap.plt", "DRACRO.CPK", "sce_module/libc.prx", "sce_module/libSceFios2.prx",
                                 "sce_module/libSceNpToolkit2.prx"}) {
            WriteAll(paths.app0 / name, "data");
        }
        if (build.regional_archive) {
            WriteAll(paths.app0 / build.regional_archive, "data");
        }
        for (const char* name : build.extra_files) {
            WriteAll(paths.app0 / name, "data");
        }
        const PackageLayer& finished = FinishedLayer(build);
        WriteAll(paths.app0 / "sce_sys" / "param.sfo",
                 PackageSfo(build, finished.app_ver, finished.sfo_version, category));
        WriteAll(paths.app0 / kPreparedMarker,
                 "{\n  \"version\": \"" + std::string(build.version) + "\",\n  \"scope\": \"full\"\n}");
        if (time_offset_seconds != 0) {
            std::error_code ec;
            fs::last_write_time(paths.app0 / kPreparedMarker,
                                fs::file_time_type::clock::now() + std::chrono::seconds(time_offset_seconds), ec);
        }
        if (with_image) {
            WriteAll(paths.image_dir / "boot.bin", "boot");
            WriteAll(paths.image_dir / "content.bin", "content");
            WriteAll(paths.image_dir / "image.json",
                     "{\n  \"title_id\": \"" + std::string(build.title_id) + "\",\n  \"app_ver\": \"" +
                         finished.app_ver + "\",\n  \"eboot_sha256\": \"" + shas[index] + "\"\n}");
        }
    }

    bool UserDataIntact() const {
        return ReadAll(save_file) == "player-save-bytes" && ReadAll(settings_file) == "language=english\n";
    }
};

// Indices in SupportedBuilds():
// 0: CUSA10454 1.00 USA, 1: CUSA10454 1.01 USA,
// 2: CUSA07001 1.00 JP,  3: CUSA07001 1.02 JP, 4: CUSA07001 1.03 JP,
// 5: CUSA10209 1.00 HK,  6: CUSA10209 1.02 HK, 7: CUSA10487 1.03 EU.
constexpr size_t kUs100 = 0;
constexpr size_t kUs101 = 1;
constexpr size_t kJp100 = 2;
constexpr size_t kJp102 = 3;
constexpr size_t kJp103 = 4;
constexpr size_t kEu103 = 7;

void TestPackageKindGates() {
    SyntheticEnv env;
    env.InstallSynthetic(kJp100, "gd", true, -20);
    env.InstallSynthetic(kJp103, "gp", true, -10);

    const fs::path base_pkg = env.temp.path / "jp-base.pkg";
    const fs::path older_pkg = env.temp.path / "jp-102.pkg";
    const fs::path active_pkg = env.temp.path / "jp-103.pkg";
    const fs::path other_title_pkg = env.temp.path / "us-101.pkg";
    WriteAll(base_pkg, MakePackage(PackageSfo(env.Build(kJp100), "01.00", "01.00", "gd")));
    WriteAll(older_pkg, MakePackage(PackageSfo(env.Build(kJp102), "01.02", "01.00", "gp")));
    WriteAll(active_pkg, MakePackage(PackageSfo(env.Build(kJp103), "01.03", "01.00", "gp")));
    WriteAll(other_title_pkg, MakePackage(PackageSfo(env.Build(kUs101), "01.01", "01.03", "gp")));

    InstallHooks expect_base;
    expect_base.expected = PackageKind::kBase;
    const InstallResult update_in_base = InstallGame(active_pkg, env.roots, expect_base, env.builds);
    CHECK_EQ(update_in_base.status, InstallStatus::kExpectedBasePackage);
    CHECK(RefusedPackageKind(update_in_base.status));

    InstallHooks expect_update;
    expect_update.expected = PackageKind::kUpdate;
    const InstallResult base_in_update = InstallGame(base_pkg, env.roots, expect_update, env.builds);
    CHECK_EQ(base_in_update.status, InstallStatus::kExpectedUpdatePackage);
    CHECK(RefusedPackageKind(base_in_update.status));

    const InstallResult other_title = InstallGame(other_title_pkg, env.roots, expect_update, env.builds);
    CHECK_EQ(other_title.status, InstallStatus::kUpdateForOtherTitle);
    CHECK_EQ(other_title.update_title_id, "CUSA10454");
    CHECK_EQ(other_title.installed_title_id, "CUSA07001");

    const InstallResult older = InstallGame(older_pkg, env.roots, expect_update, env.builds);
    CHECK_EQ(older.status, InstallStatus::kOlderUpdate);
    CHECK_EQ(older.installed_label, env.Build(kJp103).label);

    // Install update never re-applies the active update even when replace_active is true.
    expect_update.replace_active = true;
    const InstallResult already_active = InstallGame(active_pkg, env.roots, expect_update, env.builds);
    CHECK_EQ(already_active.status, InstallStatus::kUpToDate);
    CHECK(env.UserDataIntact());
}

void TestCompletePackageGatesAndReplacement() {
    SyntheticEnv env;
    env.InstallSynthetic(kJp100, "gd", true, -20);
    env.InstallSynthetic(kJp103, "gd", true, -10);

    const fs::path update_102 = env.temp.path / "jp-102.pkg";
    const fs::path update_103 = env.temp.path / "jp-103.pkg";
    WriteAll(update_102, MakePackage(PackageSfo(env.Build(kJp102), "01.02", "01.00", "gp")));
    WriteAll(update_103, MakePackage(PackageSfo(env.Build(kJp103), "01.03", "01.00", "gp")));

    InstallHooks hooks;
    hooks.expected = PackageKind::kUpdate;
    const InstallResult active_complete = InstallGame(update_103, env.roots, hooks, env.builds);
    CHECK_EQ(active_complete.status, InstallStatus::kAlreadyContainsUpdate);
    CHECK_EQ(active_complete.contained_version, "1.03");
    CHECK(active_complete.installed_complete_package);

    const InstallResult contained_older = InstallGame(update_102, env.roots, hooks, env.builds);
    CHECK_EQ(contained_older.status, InstallStatus::kAlreadyContainsUpdate);
    CHECK_EQ(contained_older.contained_version, "1.03");

    // Make base active, leaving a ready complete package in 1.03's folder: Install update activates it as-is.
    CHECK_EQ(ActivateInstalledBuild(env.roots, env.Build(kJp100), env.builds).status, InstallStatus::kActivated);
    const InstallResult reactivated = InstallGame(update_103, env.roots, hooks, env.builds);
    CHECK_EQ(reactivated.status, InstallStatus::kActivated);
    CHECK(reactivated.installed_complete_package);

    // Damage the inactive complete package: Install update refuses without replace_complete_package.
    CHECK_EQ(ActivateInstalledBuild(env.roots, env.Build(kJp100), env.builds).status, InstallStatus::kActivated);
    fs::remove(BuildPaths(env.roots, env.Build(kJp103)).image_dir / "boot.bin");
    const InstallResult broken = InstallGame(update_103, env.roots, hooks, env.builds);
    CHECK_EQ(broken.status, InstallStatus::kCompletePackageNeedsReplace);
    CHECK(broken.installed_complete_package);

    // With replace_complete_package, the refusal gate is passed (only synthetic PKG extraction fails).
    hooks.replace_complete_package = true;
    const InstallResult replace = InstallGame(update_103, env.roots, hooks, env.builds);
    CHECK(replace.status != InstallStatus::kCompletePackageNeedsReplace &&
          replace.status != InstallStatus::kAlreadyContainsUpdate && replace.status != InstallStatus::kActivated);
    CHECK(env.UserDataIntact());
}

void TestInstalledBuildsAndActivation() {
    SyntheticEnv env;
    env.InstallSynthetic(kUs100, "gd", true, -30);
    env.InstallSynthetic(kUs101, "gp", true, -20);
    env.InstallSynthetic(kJp103, "gd", false, -10);

    const std::vector<InstalledBuild> installed = InstalledBuilds(env.roots, env.builds);
    CHECK_EQ(installed.size(), 3u);
    int found = 0;
    for (const InstalledBuild& entry : installed) {
        if (entry.build == &env.Build(kUs100)) {
            CHECK_EQ(entry.provenance, InstallProvenance::kBasePackage);
            CHECK(entry.has_image && !entry.active);
            ++found;
        } else if (entry.build == &env.Build(kUs101)) {
            CHECK_EQ(entry.provenance, InstallProvenance::kUpdateLayers);
            CHECK(entry.has_image && !entry.active);
            ++found;
        } else if (entry.build == &env.Build(kJp103)) {
            CHECK_EQ(entry.provenance, InstallProvenance::kCompletePackage);
            CHECK(!entry.has_image && entry.active);
            ++found;
        }
    }
    CHECK_EQ(found, 3);

    // Broken build cannot be activated; ready build switches and then reports up to date.
    CHECK_EQ(ActivateInstalledBuild(env.roots, env.Build(kJp103), env.builds).status, InstallStatus::kIncomplete);
    CHECK_EQ(ActivateInstalledBuild(env.roots, env.Build(kUs100), env.builds).status, InstallStatus::kActivated);
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs100));
    CHECK_EQ(ActivateInstalledBuild(env.roots, env.Build(kUs100), env.builds).status, InstallStatus::kUpToDate);
    CHECK(env.UserDataIntact());
}

void TestRemoveInstalledUpdatesSafety() {
    SyntheticEnv env;
    env.InstallSynthetic(kUs101, "gp", true, -10);

    // Base missing: nothing is removed.
    const RemoveAllResult no_base = RemoveInstalledUpdatesOf(env.roots, "CUSA10454", env.builds);
    CHECK(!no_base.ok() && no_base.base_missing && no_base.removed == 0);
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kUs101)).app0 / "eboot.bin"));

    // Add ready base, plus a complete package of JP 1.03 and a separate EU build: only USA update layers are removed.
    env.InstallSynthetic(kUs100, "gd", true, -20);
    env.InstallSynthetic(kJp103, "gd", true, -15);
    env.InstallSynthetic(kEu103, "gd", true, -25);
    CHECK_EQ(InstalledUpdatesOf(env.roots, "CUSA10454", env.builds).size(), 1u);
    CHECK_EQ(InstalledUpdatesOf(env.roots, "CUSA07001", env.builds).size(), 0u);

    const RemoveAllResult removed = RemoveInstalledUpdatesOf(env.roots, "CUSA10454", env.builds);
    CHECK(removed.ok() && removed.removed == 1 && removed.failed == 0 && removed.base_selected && !removed.base_missing);
    CHECK(!fs::exists(BuildPaths(env.roots, env.Build(kUs101)).app0));
    CHECK(!fs::exists(BuildPaths(env.roots, env.Build(kUs101)).image_dir));
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kUs100)).app0 / "eboot.bin"));
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kJp103)).app0 / "eboot.bin"));
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kEu103)).app0 / "eboot.bin"));
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs100));
    CHECK(env.UserDataIntact());
}

void TestInterruptedRecoveryAndBackupPreservation() {
    SyntheticEnv env;
    const GamePaths paths = BuildPaths(env.roots, env.Build(kUs100));
    const fs::path app0_backup = paths.app0.parent_path() / (paths.app0.filename().string() + ".install-backup");
    const fs::path image_backup = paths.image_dir.parent_path() / (paths.image_dir.filename().string() + ".install-backup");
    const fs::path app0_stage = paths.app0.parent_path() / (paths.app0.filename().string() + ".install-temp");
    const fs::path image_stage = paths.image_dir.parent_path() / (paths.image_dir.filename().string() + ".install-temp");

    // Simulate interruption mid-swap: new app0 in place, old app0 in backup, image_stage still pending.
    WriteAll(paths.app0 / "eboot.bin", "new-incomplete");
    WriteAll(app0_backup / "eboot.bin", "previous-good");
    WriteAll(image_backup / "boot.bin", "previous-boot");
    WriteAll(image_stage / "boot.bin", "new-boot");
    CHECK(FinishInterruptedInstalls(env.roots, env.builds));
    CHECK_EQ(ReadAll(paths.app0 / "eboot.bin"), "previous-good");
    CHECK_EQ(ReadAll(paths.image_dir / "boot.bin"), "previous-boot");
    CHECK(!fs::exists(app0_backup) && !fs::exists(image_backup) && !fs::exists(app0_stage) && !fs::exists(image_stage));

    // Simulate interruption after swap completed (both targets in place, only backups and staging left).
    WriteAll(app0_backup / "eboot.bin", "stale-backup");
    WriteAll(app0_stage / "eboot.bin", "stale-stage");
    CHECK(FinishInterruptedInstalls(env.roots, env.builds));
    CHECK_EQ(ReadAll(paths.app0 / "eboot.bin"), "previous-good");
    CHECK(!fs::exists(app0_backup) && !fs::exists(app0_stage));

    // A first install interrupted after the app0 swap keeps its finished boot image.
    {
        SyntheticEnv fresh;
        const GamePaths first = BuildPaths(fresh.roots, fresh.Build(kUs100));
        const fs::path first_stage = first.image_dir.parent_path() / (first.image_dir.filename().string() + ".install-temp");
        WriteAll(first.app0 / "eboot.bin", "new-game");
        WriteAll(first_stage / "boot.bin", "new-boot");
        CHECK(FinishInterruptedInstalls(fresh.roots, fresh.builds));
        CHECK_EQ(ReadAll(first.app0 / "eboot.bin"), "new-game");
        CHECK_EQ(ReadAll(first.image_dir / "boot.bin"), "new-boot");
        CHECK(!fs::exists(first_stage));
    }

    // Simulate interrupted removal leftovers (.install-removing).
    const GamePaths upd = BuildPaths(env.roots, env.Build(kUs101));
    const fs::path app0_removing = upd.app0.parent_path() / (upd.app0.filename().string() + ".install-removing");
    const fs::path image_removing = upd.image_dir.parent_path() / (upd.image_dir.filename().string() + ".install-removing");
    WriteAll(app0_removing / "eboot.bin", "removing");
    WriteAll(image_removing / "boot.bin", "removing");
    CHECK(FinishInterruptedRemovals(env.roots, env.builds));
    CHECK(!fs::exists(app0_removing) && !fs::exists(image_removing));
    CHECK(env.UserDataIntact());
}

void TestUnsafePathsRejected() {
    SyntheticEnv env;
    const fs::path pkg = env.temp.path / "base.pkg";
    WriteAll(pkg, MakePackage(PackageSfo(env.Build(kUs100), "01.00", "01.03", "gd")));

    for (const GameRoots& bad : std::vector<GameRoots>{
             {{}, env.roots.image},
             {env.roots.prepared, {}},
             {".", env.roots.image},
             {"..", env.roots.image},
             {env.roots.prepared, env.roots.prepared},
             {env.temp.path / ".git" / "prepared", env.roots.image},
             {env.temp.path / ".claude" / "prepared", env.roots.image},
             {fs::path(DCP_SOURCE_DIR), env.roots.image},
         }) {
        CHECK_EQ(InstallGame(pkg, bad, {}, env.builds).status, InstallStatus::kForeignFolder);
        CHECK_EQ(ActivateInstalledBuild(bad, env.Build(kUs100), env.builds).status, InstallStatus::kForeignFolder);
    }
    CHECK_EQ(InstallGame(env.temp.path / ".git" / "x.pkg", env.roots, {}, env.builds).status, InstallStatus::kOverlapping);
    CHECK_EQ(InstallGame(env.temp.path / ".claude" / "x.pkg", env.roots, {}, env.builds).status, InstallStatus::kOverlapping);
    const fs::path staged = env.roots.prepared / (std::string(env.Build(kUs101).folder) + ".install-update");
    WriteAll(staged / "source.txt", "keep");
    CHECK_EQ(InstallGame(staged, env.roots, {}, env.builds).status, InstallStatus::kOverlapping);
    CHECK_EQ(ReadAll(staged / "source.txt"), "keep");
    CHECK(env.UserDataIntact());
}

void TestLinkedParentFolderIsAllowed() {
    SyntheticEnv env;
    env.InstallSynthetic(kUs100, "gd", true, -20);
    env.InstallSynthetic(kJp100, "gd", true, -10);
    const fs::path link = env.temp.path.parent_path() / (env.temp.path.filename().string() + "-link");
    std::error_code ec;
    fs::create_directory_symlink(env.temp.path, link, ec);
    if (ec) {
        std::printf("linked parent folder test skipped: %s\n", ec.message().c_str());
        return;
    }
    GameRoots linked;
    linked.prepared = link / "prepared";
    linked.image = link / "image";
    CHECK_EQ(ActivateInstalledBuild(linked, env.Build(kUs100), env.builds).status, InstallStatus::kActivated);
    CHECK(LastPreparedBuild(linked, env.builds) == &env.Build(kUs100));
    fs::remove(link, ec);
    CHECK(env.UserDataIntact());
}

class HeldFileLock {
public:
    explicit HeldFileLock(const fs::path& path) {
#ifdef _WIN32
        handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        held_ = handle_ != INVALID_HANDLE_VALUE;
#else
        fd_ = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        held_ = fd_ >= 0 && flock(fd_, LOCK_EX | LOCK_NB) == 0;
#endif
    }
    ~HeldFileLock() {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
#else
        if (fd_ >= 0) close(fd_);
#endif
    }
    HeldFileLock(const HeldFileLock&) = delete;
    HeldFileLock& operator=(const HeldFileLock&) = delete;
    bool held() const { return held_; }

private:
    bool held_ = false;
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

void TestInstallLockContention() {
    SyntheticEnv env;
    env.InstallSynthetic(kUs100, "gd", true, -20);
    env.InstallSynthetic(kUs101, "gp", true, -10);
    const fs::path pkg = env.temp.path / "us-base.pkg";
    WriteAll(pkg, MakePackage(PackageSfo(env.Build(kUs100), "01.00", "01.03", "gd")));
    {
        HeldFileLock other(env.temp.path / "install.lock");
        CHECK(other.held());
        CHECK_EQ(ActivateInstalledBuild(env.roots, env.Build(kUs100), env.builds).status, InstallStatus::kBusy);
        CHECK_EQ(InstallGame(pkg, env.roots, {}, env.builds).status, InstallStatus::kBusy);
        CHECK_EQ(RemoveInstalledBuild(env.roots, env.Build(kUs101), env.builds).status, RemoveStatus::kInUse);
        CHECK(!RemoveInstalledUpdatesOf(env.roots, env.Build(kUs100).title_id, env.builds).ok());
        CHECK(!FinishInterruptedInstalls(env.roots, env.builds));
        CHECK(!FinishInterruptedRemovals(env.roots, env.builds));
        CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs101));
        CHECK(fs::exists(BuildPaths(env.roots, env.Build(kUs101)).app0 / "eboot.bin"));
    }
    CHECK(FinishInterruptedInstalls(env.roots, env.builds));
    CHECK_EQ(ActivateInstalledBuild(env.roots, env.Build(kUs100), env.builds).status, InstallStatus::kActivated);
    CHECK(RemoveInstalledBuild(env.roots, env.Build(kUs101), env.builds).ok());
    CHECK(env.UserDataIntact());
}

class ChildProcess {
public:
    explicit ChildProcess(const std::vector<std::string>& arguments) {
#ifdef _WIN32
        std::wstring module(32768, L'\0');
        module.resize(GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size())));
        std::wstring command = L"\"" + module + L"\"";
        for (const std::string& argument : arguments) {
            command += L" \"" + PathFromUtf8(argument).wstring() + L"\"";
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
            process_ = process.hProcess;
            CloseHandle(process.hThread);
        }
#else
        pid_ = fork();
        if (pid_ == 0) {
            std::vector<char*> argv{const_cast<char*>("dcp-game-install-tests")};
            for (const std::string& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
            argv.push_back(nullptr);
            execv("/proc/self/exe", argv.data());
            _exit(127);
        }
#endif
    }
    // The exit code, or -1 when the process is still running after the timeout.
    int Wait(int milliseconds) {
#ifdef _WIN32
        if (!process_ || WaitForSingleObject(process_, milliseconds) != WAIT_OBJECT_0) return -1;
        DWORD code = 0;
        GetExitCodeProcess(process_, &code);
        CloseHandle(process_);
        process_ = nullptr;
        return static_cast<int>(code);
#else
        for (int waited = 0; pid_ > 0 && waited <= milliseconds; waited += 10) {
            int status = 0;
            if (waitpid(pid_, &status, WNOHANG) == pid_) {
                pid_ = -1;
                return WIFEXITED(status) ? WEXITSTATUS(status) : -2;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return -1;
#endif
    }
    void Kill() {
#ifdef _WIN32
        if (process_) {
            TerminateProcess(process_, 1);
            WaitForSingleObject(process_, 10000);
            CloseHandle(process_);
            process_ = nullptr;
        }
#else
        if (pid_ > 0) {
            kill(pid_, SIGKILL);
            waitpid(pid_, nullptr, 0);
            pid_ = -1;
        }
#endif
    }
    ~ChildProcess() { Kill(); }
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

private:
#ifdef _WIN32
    HANDLE process_ = nullptr;
#else
    pid_t pid_ = -1;
#endif
};

bool WaitForFile(const fs::path& path) {
    for (int i = 0; i < 200 && !fs::exists(path); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return fs::exists(path);
}

void TestLockIsReleasedWhenTheHoldingProcessDies() {
    SyntheticEnv env;
    env.InstallSynthetic(kUs100, "gd", true, -20);
    env.InstallSynthetic(kUs101, "gp", true, -10);
    const fs::path ready = env.temp.path / "lock-holder.ready";
    ChildProcess holder({"--hold-lock", Utf8(env.temp.path / "install.lock"), Utf8(ready)});
    CHECK(WaitForFile(ready));
    CHECK_EQ(ActivateInstalledBuild(env.roots, env.Build(kUs100), env.builds).status, InstallStatus::kBusy);
    const HeadlessOutput quiet{[](std::string_view) {}, [](std::string_view) {}};
    const std::vector<std::string> switch_args{"--switch-version", env.Build(kUs100).folder};
    const auto locate = [&](GamePaths& paths, std::string&) {
        paths = ActiveBuildPaths(env.roots, env.builds);
        return true;
    };
    CHECK_EQ(RunHeadless(switch_args, quiet, locate, env.builds), kHeadlessFailed);
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs101));
    holder.Kill();
    CHECK_EQ(RunHeadless(switch_args, quiet, locate, env.builds), kHeadlessOk);
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs100));
    CHECK(env.UserDataIntact());
}

class Gate {
public:
    void Open() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            open_ = true;
        }
        changed_.notify_all();
    }
    bool Wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, std::chrono::seconds(20), [&] { return open_; });
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool open_ = false;
};

// A holds the lock, B opens the lock file, A releases and removes it, C creates it again, then B tries to lock.
void TestLockFileRemovalNeverSharesAPath() {
    TempDir dir;
    const fs::path path = dir.path / "game" / "install.lock";
    Gate a_held, a_release, a_released, b_opened, b_resume, b_done, c_held, c_release, c_released;
    bool a_ok = false, b_ok = true, c_ok = false;
    std::atomic<int> opens{0};
    std::thread a([&] {
        {
            FileLock lock(path);
            a_ok = lock.held();
            a_held.Open();
            a_release.Wait();
        }
        a_released.Open();
    });
    CHECK(a_held.Wait());
    std::thread b([&] {
        FileLock lock(path, [&] {
            if (opens++ == 0) {
                b_opened.Open();
                b_resume.Wait();
            }
        });
        b_ok = lock.held();
        b_done.Open();
        c_release.Wait();
    });
    CHECK(b_opened.Wait());
    a_release.Open();
    CHECK(a_released.Wait());
    std::thread c([&] {
        {
            FileLock lock(path);
            c_ok = lock.held();
            c_held.Open();
            b_resume.Open();
            b_done.Wait();
            c_release.Open();
        }
        c_released.Open();
    });
    CHECK(c_held.Wait());
    c.join();
    a.join();
    b.join();
    CHECK(a_ok && c_ok);
    CHECK(!b_ok);
    {
        FileLock later(path);
        CHECK(later.held());
    }
    CHECK(!fs::exists(path));
}

bool CreateExclusive(const fs::path& path) {
#ifdef _WIN32
    const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    CloseHandle(handle);
    return true;
#else
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return false;
    close(fd);
    return true;
#endif
}

int RunLockStress(const fs::path& lock, const fs::path& dir, int rounds) {
    for (int round = 0; round < rounds; ++round) {
        for (int tries = 0;; ++tries) {
            FileLock held(lock);
            if (held.held()) {
                if (!CreateExclusive(dir / "inside")) {
                    std::ofstream(dir / "violation").put('x');
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                std::error_code ec;
                fs::remove(dir / "inside", ec);
                break;
            }
            if (tries > 20000) return 4;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    return 0;
}

void TestLockExcludesConcurrentProcesses() {
    TempDir dir;
    const fs::path lock = dir.path / "game" / "install.lock";
    fs::create_directories(dir.path / "state");
    std::vector<std::unique_ptr<ChildProcess>> children;
    for (int i = 0; i < 4; ++i) {
        children.push_back(std::make_unique<ChildProcess>(
            std::vector<std::string>{"--lock-stress", Utf8(lock), Utf8(dir.path / "state"), "60"}));
    }
    for (const auto& child : children) {
        CHECK_EQ(child->Wait(120000), 0);
    }
    CHECK(!fs::exists(dir.path / "state" / "violation"));
    CHECK(!fs::exists(dir.path / "state" / "inside"));
}

void TestHeadlessRefusesWhileGameRuns() {
    SyntheticEnv env;
    env.InstallSynthetic(kUs100, "gd", true, -20);
    env.InstallSynthetic(kUs101, "gp", true, -10);
    const fs::path pkg = env.temp.path / "us-base.pkg";
    WriteAll(pkg, MakePackage(PackageSfo(env.Build(kUs100), "01.00", "01.03", "gd")));
    bool running = true;
    const auto run = [&](const std::vector<std::string>& args) {
        struct Result {
            int code = -1;
            std::vector<std::string> out, err;
        } r;
        const HeadlessOutput output{[&](std::string_view line) { r.out.emplace_back(line); },
                                    [&](std::string_view line) { r.err.emplace_back(line); }};
        r.code = RunHeadless(
            args, output,
            [&](GamePaths& paths, std::string&) {
                paths = ActiveBuildPaths(env.roots, env.builds);
                return true;
            },
            env.builds, [&] { return running; });
        return r;
    };
    SetEnvVar("RECOMPLAUNCHER", "1");
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {"--switch-version", env.Build(kUs100).folder},
             {"--remove-updates", "--confirm"},
             {"--install", Utf8(pkg)},
             {"--install-update", Utf8(pkg)},
             {"--dcp-prepare", "--game=" + Utf8(pkg)}}) {
        const auto blocked = run(args);
        CHECK_EQ(blocked.code, kHeadlessFailed);
        CHECK(!blocked.err.empty() && blocked.err[0].find("close the game") != std::string::npos);
        CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs101));
        CHECK(fs::exists(BuildPaths(env.roots, env.Build(kUs101)).app0 / "eboot.bin"));
    }
    SetEnvVar("RECOMPLAUNCHER", nullptr);
    CHECK_EQ(run({"--check-game"}).code, kHeadlessOk);
    running = false;
    CHECK_EQ(run({"--switch-version", env.Build(kUs100).folder}).code, kHeadlessOk);
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs100));
    CHECK(!fs::exists(env.temp.path / "install.lock"));
    CHECK(env.UserDataIntact());
}

void TestPrepareRejectsUpdateOfAnotherRegionBeforeInstalling() {
    SyntheticEnv env;
    env.InstallSynthetic(kJp100, "gd", true, -20);
    const fs::path us_base = env.temp.path / "us-base.pkg";
    WriteAll(us_base, MakePackage(PackageSfo(env.Build(kUs100), "01.00", "01.03", "gd")));
    const auto run = [&](const std::vector<std::string>& args) {
        std::vector<std::string> err;
        const HeadlessOutput output{[](std::string_view) {}, [&](std::string_view line) { err.emplace_back(line); }};
        const int code = RunHeadless(
            args, output,
            [&](GamePaths& paths, std::string&) {
                paths = ActiveBuildPaths(env.roots, env.builds);
                return true;
            },
            env.builds);
        return std::make_pair(code, err);
    };
    const auto jp_update = env.temp.path / "jp-update.pkg";
    WriteAll(jp_update, MakePackage(PackageSfo(env.Build(kJp102), "01.02", "01.00", "gp")));
    SetEnvVar("RECOMPLAUNCHER", "1");
    const auto [code, err] = run({"--dcp-prepare", "--game=" + Utf8(us_base), "--update=" + Utf8(jp_update)});
    SetEnvVar("RECOMPLAUNCHER", nullptr);
    CHECK_EQ(code, kHeadlessFailed);
    CHECK(!err.empty() && err[0].find("different region") != std::string::npos);
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kJp100));
    CHECK(!fs::exists(BuildPaths(env.roots, env.Build(kUs100)).app0));
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kJp100)).app0 / "eboot.bin"));
    CHECK(env.UserDataIntact());
}

void TestHeadlessCommandsAndAuthorization() {
    SyntheticEnv env;
    env.InstallSynthetic(kUs100, "gd", true, -20);
    env.InstallSynthetic(kUs101, "gp", true, -10);

    const auto run = [&](const std::vector<std::string>& args) {
        struct Result {
            int code = -1;
            std::vector<std::string> out, err;
        } r;
        const HeadlessOutput output{[&](std::string_view line) { r.out.emplace_back(line); },
                                    [&](std::string_view line) { r.err.emplace_back(line); }};
        r.code = RunHeadless(
            args, output,
            [&](GamePaths& paths, std::string&) {
                paths = ActiveBuildPaths(env.roots, env.builds);
                return true;
            },
            env.builds);
        return r;
    };

    // Destructive --remove-updates without --confirm MUST be refused without modifying files.
    const auto unconfirmed = run({"--remove-updates"});
    CHECK_EQ(unconfirmed.code, kHeadlessUsage);
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kUs101)).app0 / "eboot.bin"));

    // --switch-version switches cleanly to an installed ready build.
    const auto switched = run({"--switch-version", env.Build(kUs100).folder});
    CHECK_EQ(switched.code, kHeadlessOk);
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs100));

    // --switch-version rejects unknown folders.
    CHECK_EQ(run({"--switch-version", "CUSA99999-1.00"}).code, kHeadlessFailed);

    // --install-update refuses a base package.
    const fs::path base_pkg = env.temp.path / "us-base.pkg";
    WriteAll(base_pkg, MakePackage(PackageSfo(env.Build(kUs100), "01.00", "01.03", "gd")));
    CHECK_EQ(run({"--install-update", Utf8(base_pkg)}).code, kHeadlessFailed);

    // DCP_GAME_BUILD pin blocks headless destructive/install operations.
    SetEnvVar(kPinnedBuildVariable, "CUSA10454-1.00");
    CHECK_EQ(run({"--remove-updates", "--confirm"}).code, kHeadlessFailed);
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kUs101)).app0 / "eboot.bin"));
    SetEnvVar(kPinnedBuildVariable, nullptr);

    // Explicit authorization (--confirm) removes the update and keeps base, saves and settings intact.
    const auto confirmed = run({"--remove-updates", "--confirm"});
    CHECK_EQ(confirmed.code, kHeadlessOk);
    CHECK(!fs::exists(BuildPaths(env.roots, env.Build(kUs101)).app0));
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kUs100)).app0 / "eboot.bin"));

    // --check-game reports ready on the active base build.
    CHECK_EQ(run({"--check-game"}).code, kHeadlessOk);
    CHECK(env.UserDataIntact());
}

void TestAllEightSupportedBuilds() {
    const auto supported = SupportedBuilds();
    CHECK_EQ(supported.size(), 8u);
    for (const GameBuild& build : supported) {
        const std::string display = BuildDisplayName(build);
        CHECK(!display.empty());
        CHECK_EQ(display, std::string(build.label));
        const std::string duplicated = std::string(build.region) + " \xC2\xB7 " + build.region;
        CHECK(display.find(duplicated) == std::string::npos);
        if (build.layers.size() > 1) {
            CHECK(BaseBuildOf(build, supported) != nullptr);
        } else {
            CHECK(BaseBuildOf(build, supported) == nullptr);
        }
    }
    for (int s = 0; s <= static_cast<int>(InstallStatus::kBusy); ++s) {
        const InstallMessage msg = DescribeInstall(static_cast<InstallStatus>(s));
        CHECK(!msg.title.empty() && !msg.text.empty());
    }
}

class HeadlessInstallUi {
public:
    HeadlessInstallUi() : context_(ImGui::CreateContext()) {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1000, 700);
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
    }

    ~HeadlessInstallUi() { ImGui::DestroyContext(context_); }

    void Frames(int count = 1) const {
        for (int frame = 0; frame < count; ++frame) {
            ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(800, 420));
            ImGui::Begin("Play", nullptr, ImGuiWindowFlags_NoTitleBar);
            draw();
            ImGui::End();
            ImGui::Render();
        }
    }

    void Click(ImVec2 point) const {
        ImGui::GetIO().AddMousePosEvent(point.x, point.y);
        Frames(2);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        Frames();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        Frames(2);
    }

    static ImVec2 ItemCenter() {
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        return ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
    }

    const ImGuiPopupData* Popup() const {
        return context_->OpenPopupStack.empty() ? nullptr : &context_->OpenPopupStack.back();
    }

    std::function<void()> draw;

private:
    ImGuiContext* context_;
};

void TestInstallSourceMenus() {
    localization::SetActiveLanguage("english");
    HeadlessInstallUi ui;
    std::array<ImVec2, 2> buttons;
    std::optional<InstallSelection> picked;
    ui.draw = [&] {
        ImGui::BeginTable("##install_rows", 2);
        for (const PackageKind kind : {PackageKind::kBase, PackageKind::kUpdate}) {
            const bool update = kind == PackageKind::kUpdate;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            const bool clicked = ImGui::Button(update ? "Install update..." : "Install game...", ImVec2(230, 0));
            buttons[update] = HeadlessInstallUi::ItemCenter();
            if (const auto choice = InstallSourceMenu(clicked, kind)) picked = choice;
        }
        ImGui::EndTable();
    };
    ui.Frames(3);
    ImGuiID game_popup = 0;
    for (const PackageKind kind : {PackageKind::kBase, PackageKind::kUpdate}) {
        for (const InstallSource source : {InstallSource::kPackage, InstallSource::kFolder}) {
            picked.reset();
            ui.Click(buttons[kind == PackageKind::kUpdate]);
            ui.Frames(4);
            CHECK(!picked);
            const ImGuiPopupData* popup = ui.Popup();
            CHECK(popup && popup->Window);
            if (!popup || !popup->Window) return;
            if (kind == PackageKind::kBase) game_popup = popup->PopupId;
            else CHECK(popup->PopupId != game_popup);
            const ImVec2 start = popup->Window->DC.CursorStartPos;
            const float row_height = popup->Window->DC.PrevLineSize.y + ImGui::GetStyle().ItemSpacing.y;
            ui.Click(ImVec2(start.x + 30, start.y + 5 + (source == InstallSource::kFolder ? row_height : 0)));
            CHECK(!ui.Popup());
            CHECK(picked && picked->kind == kind && picked->source == source);
            if (!picked) return;

            std::string chooser_title;
            const SourceChoosers chooser{
                [&](const std::string& title, const std::vector<trg::FileFilter>& filters) {
                    chooser_title = title;
                    CHECK_EQ(filters.front().patterns, "*.pkg");
                    return "package.pkg";
                },
                [&](const std::string& title) {
                    chooser_title = title;
                    return "extracted";
                }};
            CHECK_EQ(ChooseInstallSource(picked->source, chooser, picked->kind),
                     source == InstallSource::kPackage ? "package.pkg" : "extracted");
            CHECK_EQ(chooser_title.find("update") != std::string::npos, kind == PackageKind::kUpdate);
        }
    }
}

ImVec2 FindDialogButton(const HeadlessInstallUi& ui, const ImGuiWindow& window, const char* label) {
    // The buttons are in the dialog's scrolling body, a child of the popup.
    ImGuiID id = const_cast<ImGuiWindow&>(window).GetID(label);
    for (ImGuiWindow* child : ImGui::GetCurrentContext()->Windows) {
        if (child->Active && child->ParentWindow == &window) id = child->GetID(label);
    }
    for (float y = window.Pos.y + 2; y < window.Pos.y + window.Size.y; y += 3) {
        const ImVec2 point(window.Pos.x + window.Size.x * 0.5f, y);
        ImGui::GetIO().AddMousePosEvent(point.x, point.y);
        ui.Frames(2);
        if (ImGui::GetCurrentContext()->HoveredId == id) return point;
    }
    return ImVec2(-1, -1);
}

void TestMobileInstallDialog() {
    CHECK_EQ(TouchHeight(48.0f, 0.0f, 2.0f), 56.0f);
    CHECK(TouchHeight(48.0f, 2.5f, 2.07f) * 2.07f >= 48.0f * 2.5f - 0.01f);
    CHECK(TouchHeight(48.0f, 3.0f, 3.0f) >= 48.0f - 0.01f);
    for (const char* language : {"english", "brazilian_portuguese"}) {
        localization::SetActiveLanguage(language);
        const bool portuguese = std::string(language) != "english";
        HeadlessInstallUi ui;
        const trg::Theme theme = trg::Theme::Midnight();
        const trg::Fonts fonts;
        for (const PackageKind kind : {PackageKind::kBase, PackageKind::kUpdate}) {
            for (const bool reinstall : {false, true}) {
                for (const ImVec2 viewport : {ImVec2(1000, 700), ImVec2(560, 300)}) {
                    ImGui::GetIO().DisplaySize = viewport;
                    const InstallSourceDialog dialog{{&theme, &fonts, 1.0f, TouchHeight(48.0f, 2.0f, 2.0f)}, reinstall};
                    ImVec2 button;
                    std::optional<InstallSelection> picked;
                    int picks = 0;
                    ui.draw = [&] {
                        const bool clicked = ImGui::Button("Install", ImVec2(230, 0));
                        button = HeadlessInstallUi::ItemCenter();
                        if (const auto choice = InstallSourceMenu(clicked, kind, &dialog)) {
                            picked = choice;
                            ++picks;
                        }
                    };
                    ui.Frames(3);
                    const auto open_dialog = [&] {
                        ui.Click(button);
                        ui.Frames(3);
                        CHECK(ui.Popup() && ui.Popup()->Window);
                        return ui.Popup() ? ui.Popup()->Window : nullptr;
                    };
                    ImGuiWindow* window = open_dialog();
                    if (!window) return;
                    CHECK(window->Pos.x >= 0 && window->Pos.y >= 0 && window->Pos.x + window->Size.x <= viewport.x + 0.5f &&
                          window->Pos.y + window->Size.y <= viewport.y + 0.5f);
                    const char* package = InstallSourceLabel(InstallSource::kPackage);
                    const char* folder = InstallSourceLabel(InstallSource::kFolder);
                    CHECK(portuguese == (std::string(package) != "From PKG file..."));

                    const ImVec2 outside(viewport.x - 2, 2);
                    ui.Click(outside);
                    CHECK(!ui.Popup() && picks == 0);

                    window = open_dialog();
                    if (!window) return;
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
                    ui.Frames(2);
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
                    ui.Frames(2);
                    CHECK(!ui.Popup() && picks == 0);

                    window = open_dialog();
                    if (!window) return;
                    const ImVec2 cancel = FindDialogButton(ui, *window, Tr("Cancel"));
                    CHECK(cancel.y > 0);
                    ui.Click(cancel);
                    CHECK(!ui.Popup() && picks == 0);

                    for (const InstallSource source : {InstallSource::kPackage, InstallSource::kFolder}) {
                        window = open_dialog();
                        if (!window) return;
                        const ImVec2 target =
                            FindDialogButton(ui, *window, source == InstallSource::kPackage ? package : folder);
                        CHECK(target.y > 0);
                        ui.Click(target);
                        CHECK(!ui.Popup() && picks == 1 && picked && picked->kind == kind && picked->source == source);
                        picks = 0;
                        picked.reset();
                    }
                }
            }
        }
    }
    localization::SetActiveLanguage("english");
}

void TestVersionRemovalDialog() {
    SyntheticEnv env;
    env.InstallSynthetic(kJp100, "gd", true, -30);
    env.InstallSynthetic(kJp102, "gp", true, -20);
    env.InstallSynthetic(kJp103, "gp", true, -10);
    auto installed = InstalledBuilds(env.roots, env.builds);
    HeadlessInstallUi ui;
    RemoveVersionDialog dialog;
    std::map<const GameBuild*, ImVec2> buttons;
    RemoveVersionChoice choice = RemoveVersionChoice::kNone;
    ui.draw = [&] {
        ImGui::BeginTable("##version_rows", 2);
        for (const InstalledBuild& entry : installed) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            ImGui::PushID(entry.build->folder);
            if (RemoveVersionButton()) dialog.Request(env.roots, *entry.build, entry.active, nullptr, env.builds);
            buttons[entry.build] = HeadlessInstallUi::ItemCenter();
            ImGui::PopID();
        }
        ImGui::EndTable();
        const GameBuild* target = dialog.target();
        const RemoveVersionChoice next = dialog.Draw(1.0f);
        if (next == RemoveVersionChoice::kNone) return;
        choice = next;
        if (choice == RemoveVersionChoice::kConfirmed) {
            CHECK(RemoveInstalledBuild(env.roots, *target, env.builds).ok());
            installed = InstalledBuilds(env.roots, env.builds);
        }
    };
    const auto open = [&](size_t index) {
        choice = RemoveVersionChoice::kNone;
        ui.Click(buttons.at(&env.Build(index)));
        ui.Frames(4);
        CHECK_EQ(dialog.target(), &env.Build(index));
        CHECK(choice == RemoveVersionChoice::kNone && ui.Popup());
    };
    const auto click_dialog = [&](float button_offset) {
        const ImGuiPopupData* popup = ui.Popup();
        CHECK(popup && popup->Window);
        if (!popup || !popup->Window) return;
        const ImGuiWindow& window = *popup->Window;
        ui.Click(ImVec2(window.DC.CursorStartPos.x + button_offset, window.DC.CursorPosPrevLine.y + 6));
        CHECK(!ui.Popup() && !dialog.target());
    };

    ui.Frames(3);
    open(kJp100);
    CHECK(dialog.blocked());
    CHECK(dialog.message().find(env.Build(kJp102).label) != std::string::npos);
    CHECK(dialog.message().find(env.Build(kJp103).label) != std::string::npos);
    click_dialog(12);
    CHECK(choice == RemoveVersionChoice::kAcknowledged && installed.size() == 3);

    open(kJp102);
    CHECK(!dialog.blocked() && dialog.message().find(env.Build(kJp102).label) != std::string::npos);
    click_dialog(45);
    CHECK(choice == RemoveVersionChoice::kCancelled && installed.size() == 3);
    CHECK_EQ(InstalledBuilds(env.roots, env.builds).size(), 3u);
    open(kJp102);
    click_dialog(155);
    CHECK(choice == RemoveVersionChoice::kConfirmed && installed.size() == 2);
    CHECK_EQ(LastPreparedBuild(env.roots, env.builds), &env.Build(kJp103));

    open(kJp103);
    CHECK(dialog.message().find(env.Build(kJp100).label) != std::string::npos);
    click_dialog(155);
    CHECK(choice == RemoveVersionChoice::kConfirmed && installed.size() == 1 && installed.front().active);
    CHECK_EQ(LastPreparedBuild(env.roots, env.builds), &env.Build(kJp100));

    open(kJp100);
    CHECK(dialog.message().find("Install game") != std::string::npos);
    click_dialog(155);
    CHECK(choice == RemoveVersionChoice::kConfirmed && installed.empty());
    CHECK(CheckGameFiles(ActiveBuildPaths(env.roots, env.builds), env.builds).state == GameFileState::kMissing);
    CHECK(env.UserDataIntact());
}

void TestRemovalRollback() {
    SyntheticEnv env;
    env.InstallSynthetic(kUs100, "gd", true, -20);
    env.InstallSynthetic(kUs101, "gp", true, -10);
    const GameBuild& update = env.Build(kUs101);
    const GamePaths paths = BuildPaths(env.roots, update);
#ifdef _WIN32
    const HANDLE lock = CreateFileW(paths.image_dir.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    if (lock == INVALID_HANDLE_VALUE) return;
#else
    if (geteuid() == 0) {
        std::puts("Removal rollback permission test skipped as root.");
        return;
    }
    fs::permissions(env.roots.image, fs::perms::owner_read | fs::perms::owner_exec);
#endif
    const RemoveBuildResult result = RemoveInstalledBuild(env.roots, update, env.builds);
#ifdef _WIN32
    CloseHandle(lock);
#else
    fs::permissions(env.roots.image, fs::perms::owner_all);
#endif
    CHECK_EQ(result.status, RemoveStatus::kInUse);
    CHECK_EQ(LastPreparedBuild(env.roots, env.builds), &update);
    CHECK_EQ(CheckGameFiles(paths, env.builds).state, GameFileState::kValid);
    CHECK(env.UserDataIntact());
}

void TestIndividualVersionRemovalAndFallback() {
    SyntheticEnv env;

    // Empty roots -> no installed builds (uninstalled supported profiles excluded).
    CHECK(InstalledBuilds(env.roots, env.builds).empty());

    // Legacy installation detection (v0.5.0 marker with version "1.03" in v1.03 folder).
    env.InstallSynthetic(kUs100, "gd", true, -40);
    WriteAll(BuildPaths(env.roots, env.Build(kUs100)).app0 / kPreparedMarker,
             "{\n  \"version\": \"1.03\",\n  \"scope\": \"full\"\n}");
    {
        std::error_code legacy_ec;
        fs::last_write_time(BuildPaths(env.roots, env.Build(kUs100)).app0 / kPreparedMarker,
                            fs::file_time_type::clock::now() - std::chrono::seconds(40), legacy_ec);
    }
    CHECK_EQ(InstalledBuilds(env.roots, env.builds).size(), 1u);

    // Install JP base + JP 1.02 update (with hard-linked shared file) + EU standalone complete build.
    env.InstallSynthetic(kJp100, "gd", true, -30);
    env.InstallSynthetic(kJp102, "gp", true, -20);
    env.InstallSynthetic(kEu103, "gd", true, -10);

    // Share a hard-linked file between JP base and JP 1.02 update.
    const fs::path base_cpk = BuildPaths(env.roots, env.Build(kJp100)).app0 / "DRACRO.CPK";
    const fs::path upd_cpk = BuildPaths(env.roots, env.Build(kJp102)).app0 / "DRACRO.CPK";
    std::error_code ec;
    fs::remove(upd_cpk, ec);
    fs::create_hard_link(base_cpk, upd_cpk, ec);
    if (ec) {
        WriteAll(upd_cpk, "data");
    }

    // Refusing removal of a required base game (JP 1.00 while JP 1.02 is installed).
    const RemoveBuildResult refused_base = RemoveInstalledBuild(env.roots, env.Build(kJp100), env.builds);
    CHECK_EQ(refused_base.status, RemoveStatus::kHasDependentUpdates);
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kJp100)).app0 / "eboot.bin"));
    CHECK(fs::exists(BuildPaths(env.roots, env.Build(kJp102)).app0 / "eboot.bin"));

    // Removing an inactive update (EU 1.03 is active; remove JP 1.02): active unchanged, base hard-linked file intact.
    const RemoveBuildResult inactive_upd = RemoveInstalledBuild(env.roots, env.Build(kJp102), env.builds);
    CHECK(inactive_upd.ok() && !inactive_upd.was_active);
    CHECK(!fs::exists(BuildPaths(env.roots, env.Build(kJp102)).app0));
    CHECK_EQ(ReadAll(base_cpk), "data");
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kEu103));

    // Re-install JP 1.02 as active and remove it: must fall back to same-region base JP 1.00.
    env.InstallSynthetic(kJp102, "gp", true, 10);
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kJp102));
    const RemoveBuildResult active_upd = RemoveInstalledBuild(env.roots, env.Build(kJp102), env.builds);
    CHECK(active_upd.ok() && active_upd.was_active && active_upd.fallback_build == &env.Build(kJp100));
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kJp100));

    // Now JP 1.00 has no dependent updates: removing active JP 1.00 falls back to first ready build (US 1.00).
    const RemoveBuildResult active_base = RemoveInstalledBuild(env.roots, env.Build(kJp100), env.builds);
    CHECK(active_base.ok() && active_base.was_active && active_base.fallback_build == &env.Build(kUs100));
    CHECK(LastPreparedBuild(env.roots, env.builds) == &env.Build(kUs100));

    // Remove standalone complete build EU 1.03, then remove the last remaining build US 1.00.
    CHECK(RemoveInstalledBuild(env.roots, env.Build(kEu103), env.builds).ok());
    const RemoveBuildResult last = RemoveInstalledBuild(env.roots, env.Build(kUs100), env.builds);
    CHECK(last.ok() && last.was_active && last.fallback_build == nullptr);
    CHECK(InstalledBuilds(env.roots, env.builds).empty());
    CHECK(LastPreparedBuild(env.roots, env.builds) == nullptr);

    // Interrupted removal recovery for a base build (.install-removing).
    const GamePaths base_paths = BuildPaths(env.roots, env.Build(kUs100));
    const fs::path aside = base_paths.app0.parent_path() / (base_paths.app0.filename().string() + ".install-removing");
    WriteAll(aside / "eboot.bin", "leftover");
    CHECK(FinishInterruptedRemovals(env.roots, env.builds));
    CHECK(!fs::exists(aside));
    CHECK(env.UserDataIntact());
}

} // namespace
} // namespace dcp

int main(int argc, char** argv) {
    if (argc == 5 && std::string_view(argv[1]) == "--lock-stress") {
        return dcp::RunLockStress(dcp::PathFromUtf8(argv[2]), dcp::PathFromUtf8(argv[3]), std::atoi(argv[4]));
    }
    if (argc == 4 && std::string_view(argv[1]) == "--hold-lock") {
        dcp::HeldFileLock lock(argv[2]);
        if (!lock.held()) {
            return 3;
        }
        std::ofstream(argv[3]).put('x');
        std::this_thread::sleep_for(std::chrono::seconds(120));
        return 0;
    }
    dcp::TestPackageKindGates();
    dcp::TestCompletePackageGatesAndReplacement();
    dcp::TestInstalledBuildsAndActivation();
    dcp::TestRemoveInstalledUpdatesSafety();
    dcp::TestInterruptedRecoveryAndBackupPreservation();
    dcp::TestUnsafePathsRejected();
    dcp::TestLinkedParentFolderIsAllowed();
    dcp::TestInstallLockContention();
    dcp::TestLockIsReleasedWhenTheHoldingProcessDies();
    dcp::TestLockFileRemovalNeverSharesAPath();
    dcp::TestLockExcludesConcurrentProcesses();
    dcp::TestHeadlessRefusesWhileGameRuns();
    dcp::TestPrepareRejectsUpdateOfAnotherRegionBeforeInstalling();
    dcp::TestHeadlessCommandsAndAuthorization();
    dcp::TestAllEightSupportedBuilds();
    dcp::TestInstallSourceMenus();
    dcp::TestMobileInstallDialog();
    dcp::TestVersionRemovalDialog();
    dcp::TestRemovalRollback();
    dcp::TestIndividualVersionRemovalAndFallback();

    std::printf("game install tests: %d checks, %d failures\n", dcp::g_checks, dcp::g_failures);
    return dcp::g_failures == 0 ? 0 : 1;
}
