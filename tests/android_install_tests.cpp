// The Android game installation (android/native/install_session.cpp) on the desktop: stages, source metadata for every
// supported build, invalid and unsupported packages, descriptors, 64-bit sizes, the storage plan, cancellation and
// failures that keep the existing installation, and the installed layout the loader check reads.
// Run: dcp-android-install-tests

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "android_install_support.h"
#include "game_files.h"
#include "game_install.h"
#include "install_benchmark.h"
#include "install_session.h"
#include "pkg_extract.h"
#include "updater/update_paths.h"
#include "utf8.h"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>

#include "game_import.h"
#endif

namespace fs = std::filesystem;

namespace dcp {
namespace {

// No staging or backup folder of the installer is left next to the builds.
bool NoInstallerResidue(const fs::path& game_dir) {
    std::error_code ec;
    for (const fs::path& root : {game_dir / "prepared", game_dir / "image"}) {
        if (!fs::is_directory(root, ec)) continue;
        for (const fs::directory_entry& entry : fs::directory_iterator(root, ec)) {
            const std::string name = Utf8(entry.path().filename());
            if (Contains(name, ".install-temp") || Contains(name, ".install-backup")) return false;
        }
    }
    return true;
}

void TestStages() {
    const char* names[] = {"Reading game metadata", "Validating source", "Extracting or importing files",
                           "Preparing executable", "Generating runtime data", "Validating installation",
                           "Activating installation"};
    for (int i = 1; i <= 7; ++i) CHECK(std::string_view(android::StageName(android::Stage(i))) == names[i - 1]);
    using android::Stage;
    CHECK(android::StageOfPhase("Checking the package...") == Stage::kValidate);
    CHECK(android::StageOfPhase("Checking the game folder...") == Stage::kValidate);
    CHECK(android::StageOfPhase("Unpacking the game files...") == Stage::kExtract);
    CHECK(android::StageOfPhase("Unpacking the update...") == Stage::kExtract);
    CHECK(android::StageOfPhase("Copying the game files...") == Stage::kExtract);
    CHECK(android::StageOfPhase("Checking the game files...") == Stage::kExecutable);
    CHECK(android::StageOfPhase("Preparing the game...") == Stage::kRuntimeData);
    CHECK(android::StageOfPhase("Verifying the installation...") == Stage::kVerify);
    CHECK(android::StageOfPhase("Finishing...") == Stage::kActivate);

    const GameRoots roots = android::RootsOf(fs::path("files") / "game");
    CHECK(roots.prepared == fs::path("files") / "game" / "prepared");
    CHECK(roots.image == fs::path("files") / "game" / "image");
}

void TestEveryBuildAndLayer() {
    const auto builds = SupportedBuilds();
    CHECK(builds.size() == 8);
    std::vector<std::string> regions;
    for (const GameBuild& build : builds) {
        for (const PackageLayer& layer : build.layers) {
            const android::SourceInfo info = android::DescribeSfo(LayerSfo(build, layer, layer.update ? "gp" : "gd"));
            CHECK(info.build != nullptr);
            if (!info.build) {
                std::printf("  unidentified: %s %s\n", build.label, layer.app_ver);
                continue;
            }
            CHECK(std::string_view(info.build->title_id) == build.title_id);
            CHECK(info.update == layer.update);
            CHECK(info.content_id == build.content_id);
            const std::string summary = android::SourceSummary(info);
            CHECK(Contains(summary, build.title_id) && Contains(summary, info.build->region));
            CHECK(Contains(summary, BuildMetadataText(*info.build)));
            const std::string text = android::SourceText(info);
            CHECK(Contains(text, "content ID: " + std::string(build.content_id)));
            CHECK(Contains(text, layer.update ? "update (gp)" : "base game (gd)"));
        }
        regions.push_back(build.region);
        const std::string status = android::RuntimeStatus(&build);
        const bool target = std::string_view(build.title_id) == "CUSA10454" &&
                            std::string_view(FinishedLayer(build).app_ver) == "01.00";
        CHECK(Contains(status, target ? "bring-up target" : "not a runtime target on Android yet"));
    }
    std::sort(regions.begin(), regions.end());
    regions.erase(std::unique(regions.begin(), regions.end()), regions.end());
    CHECK(regions.size() >= 4);
    CHECK(Contains(android::RuntimeStatus(nullptr), "no supported build"));
}

void TestUnsupportedSources() {
    const android::SourceInfo other = android::DescribeSfo(MakeSfo({{"TITLE", "Another Game"},
                                                                    {"TITLE_ID", "CUSA00001"},
                                                                    {"CONTENT_ID", "UP0000-CUSA00001_00-ANOTHERGAME00000"},
                                                                    {"APP_VER", "01.00"},
                                                                    {"VERSION", "01.00"},
                                                                    {"CATEGORY", "gd"}}));
    CHECK(other.build == nullptr && !other.identity.empty());
    CHECK(Contains(android::SourceText(other), "not a supported Dragon's Crown Pro build"));
    CHECK(Contains(android::SourceSummary(other), "not a supported build"));

    const GameBuild& us = SupportedBuilds()[kUs100];
    const android::SourceInfo wrong_version =
        android::DescribeSfo(MakeSfo({{"TITLE_ID", us.title_id}, {"CONTENT_ID", us.content_id}, {"APP_VER", "09.99"},
                                      {"VERSION", "09.99"}, {"CATEGORY", "gp"}}));
    CHECK(wrong_version.build == nullptr);
    CHECK(android::DescribeSfo(std::string("not an sfo")).build == nullptr);
}

void TestStoragePlan() {
    const uint64_t gib = 1ull << 30;
    CHECK(android::PlanStorage(0, 1).enough());
    CHECK(android::PlanStorage(0, 1).required == 0);
    const android::StoragePlan tight = android::PlanStorage(6 * gib, 6 * gib);
    CHECK(tight.required == 6 * gib + android::kStorageMargin && !tight.enough());
    CHECK(android::PlanStorage(6 * gib, 6 * gib + android::kStorageMargin).enough());
    CHECK(Contains(android::StorageText(tight), "6400 MiB needed"));
    CHECK(Contains(android::StorageText(android::PlanStorage(0, 512ull << 20)), "no new game data"));
}

android::InstallOutcome Run(const fs::path& source, const fs::path& game_dir, std::span<const GameBuild> builds,
                            bool cancel = false, int fd = -1) {
    android::InstallRequest request;
    request.fd = fd;
    request.name = "test source";
    request.source = source;
    request.game_dir = game_dir;
    android::InstallObserver observer;
    observer.stage = [](android::Stage stage, const std::string&) { CHECK(int(stage) >= 1 && int(stage) <= 7); };
    observer.progress = [cancel](uint64_t done, uint64_t total) {
        CHECK(done <= total || total == 0);
        return !cancel;
    };
    return android::RunInstall(request, observer, builds);
}

void TestInvalidPackages() {
    SyntheticBuilds env;
    const fs::path game = env.temp.path / "game";
    env.Install(game, kJp103);

    const fs::path junk = env.temp.path / "junk.pkg";
    WriteAll(junk, std::string(0x2000, 'x'));
    android::InstallOutcome out = Run(junk, game, env.builds);
    CHECK(out.status == InstallStatus::kNotPackage && !out.ok());

    const GameBuild& us = env.builds[kUs100];
    const fs::path truncated = env.temp.path / "truncated.pkg";
    WriteAll(truncated, MakePackage(LayerSfo(us, us.layers[0], "gd"), us.content_id, 5ull << 30));
    out = Run(truncated, game, env.builds);
    CHECK(out.status == InstallStatus::kIncomplete);
    CHECK(Contains(out.report, std::to_string(5ull << 30)));

    // Header and param.sfo only: identified, then refused without touching the installed build.
    const fs::path header_only = env.temp.path / "header.pkg";
    WriteAll(header_only, MakePackage(LayerSfo(us, us.layers[0], "gd"), us.content_id));
    out = Run(header_only, game, env.builds);
    CHECK(!out.ok());
    CHECK(out.source.build && std::string_view(out.source.build->title_id) == "CUSA10454");
    CHECK(Contains(out.report, "package content ID: " + std::string(us.content_id)));
    CHECK(Contains(out.report, "the previous installation is unchanged") || out.status == InstallStatus::kNotPackage);
    CHECK(env.Valid(game, kJp103));
    CHECK(NoInstallerResidue(game));
    CHECK(fs::exists(header_only) && ReadAll(header_only).size() == 0x1020 + LayerSfo(us, us.layers[0], "gd").size());

    const fs::path missing_folder = env.temp.path / "empty-folder";
    fs::create_directories(missing_folder);
    out = Run(missing_folder, game, env.builds);
    CHECK(out.status == InstallStatus::kNotGameFolder);
    CHECK(env.Valid(game, kJp103));
}

void TestFolderCancelAndFailureKeepInstall() {
    SyntheticBuilds env;
    const fs::path game = env.temp.path / "game";
    env.Install(game, kJp103);
    const std::string before = ReadAll(BuildPaths(android::RootsOf(game), env.builds[kJp103]).app0 / "eboot.bin");

    const fs::path folder = env.temp.path / "source" / "CUSA10454";
    env.WriteGame(folder, kUs100);
    const std::string source_sfo = ReadAll(folder / "sce_sys" / "param.sfo");

    android::InstallOutcome out = Run(folder, game, env.builds, true);
    CHECK(out.status == InstallStatus::kCancelled);
    CHECK(Contains(out.report, "the previous installation is unchanged"));
    CHECK(out.source.build && std::string_view(out.source.build->title_id) == "CUSA10454");
    CHECK(env.Valid(game, kJp103));
    CHECK(LastPreparedBuild(android::RootsOf(game), env.builds) &&
          std::string_view(LastPreparedBuild(android::RootsOf(game), env.builds)->title_id) == "CUSA07001");
    CHECK(NoInstallerResidue(game));
    CHECK(!fs::exists(BuildPaths(android::RootsOf(game), env.builds[kUs100]).app0 / kPreparedMarker));

    // A synthetic executable cannot be prepared: the install fails after unpacking and the installed build stays.
    out = Run(folder, game, env.builds);
    CHECK(!out.ok());
    CHECK(Contains(out.report, "the previous installation is unchanged"));
    CHECK(env.Valid(game, kJp103));
    CHECK(ReadAll(BuildPaths(android::RootsOf(game), env.builds[kJp103]).app0 / "eboot.bin") == before);
    CHECK(NoInstallerResidue(game));
    CHECK(ReadAll(folder / "sce_sys" / "param.sfo") == source_sfo);
}

// The installed, active build again: up to date at once with a consistent report; Reinstall runs the whole installation,
// and when that fails (a synthetic executable cannot be prepared) the installed build stays.
void TestAlreadyInstalledAndReinstall() {
    SyntheticBuilds env;
    const fs::path game = env.temp.path / "game";
    env.Install(game, kUs100);
    const fs::path folder = env.temp.path / "source" / "CUSA10454";
    env.WriteGame(folder, kUs100);

    android::InstallOutcome out = Run(folder, game, env.builds);
    CHECK(out.status == InstallStatus::kUpToDate && out.ok());
    CHECK(Contains(out.report, "(already installed)"));
    CHECK(Contains(out.report, "bring-up target"));
    CHECK(!Contains(out.report, "no supported build"));
    CHECK(env.Valid(game, kUs100));

    android::InstallRequest request;
    request.name = "test source";
    request.source = folder;
    request.game_dir = game;
    request.reinstall = true;
    request.heartbeat_seconds = 0.001;
    std::mutex mutex;
    std::vector<std::string> lines;
    int deepest = 0;
    android::InstallObserver observer;
    observer.stage = [&](android::Stage stage, const std::string&) { deepest = std::max(deepest, int(stage)); };
    observer.log = [&](const std::string& line) {
        std::lock_guard<std::mutex> lock(mutex);
        lines.push_back(line);
    };
    out = android::RunInstall(request, observer, env.builds);
    CHECK(out.status != InstallStatus::kUpToDate);
    CHECK(deepest >= int(android::Stage::kExtract));
    CHECK(Contains(out.report, "the previous installation is unchanged"));
    CHECK(env.Valid(game, kUs100));
    CHECK(NoInstallerResidue(game));
    std::lock_guard<std::mutex> lock(mutex);
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string& line) {
        return Contains(line, "install environment:") && Contains(line, "reinstall (full extraction)") &&
               Contains(line, "pipelined in 3 threads") && Contains(line, "heartbeat every 0 s");
    }));
    for (const std::string& line : lines) {
        if (line.starts_with("heartbeat:")) CHECK(Contains(line, "/7, "));
    }
}

void TestHeartbeatText() {
    using Sample = android::HeartbeatSample;
    Sample before;
    before.monotonic_ns = 100'000'000'000;
    before.boot_ns = 500'000'000'000;
    before.process_cpu_ns = 7'000'000'000;
    Sample idle = before;
    idle.monotonic_ns += 10'000'000'000;
    idle.boot_ns += 10'000'000'000;
    idle.process_cpu_ns += 500'000'000;
    idle.stage = 5;
    std::string text = android::HeartbeatText(before, idle, 10);
    CHECK(text == "heartbeat: stage 5/7, 10.0 s since the last, device asleep 0.0 s, process CPU 0.5 s");

    // The device slept 300 s of a late beat; the writer has been blocked in one write for 42 s.
    Sample blocked = idle;
    blocked.stage = 3;
    blocked.extracting = true;
    blocked.written = 2048ull << 20;
    blocked.read.activity = ExtractMonitor::kWaitingForBuffer;
    blocked.read.since_ns = idle.monotonic_ns;
    blocked.decode.activity = ExtractMonitor::kWaitingForData;
    blocked.decode.since_ns = idle.monotonic_ns;
    blocked.write.activity = ExtractMonitor::kWriting;
    blocked.write.since_ns = idle.monotonic_ns + 18'000'000'000;
    blocked.read.cpu_ns = blocked.decode.cpu_ns = blocked.write.cpu_ns = 1;
    blocked.ready_queued = 2;
    blocked.monotonic_ns = idle.monotonic_ns + 60'000'000'000;
    blocked.boot_ns = idle.boot_ns + 360'000'000'000;
    blocked.process_cpu_ns = idle.process_cpu_ns + 100'000'000;
    text = android::HeartbeatText(idle, blocked, 10);
    CHECK(Contains(text, "stage 3/7, 60.0 s since the last (late), device asleep 300.0 s, process CPU 0.1 s"));
    CHECK(Contains(text, "extraction 2048 MiB written (34.1 MiB/s)"));
    CHECK(Contains(text, "read waiting for a free buffer for 60.0 s"));
    CHECK(Contains(text, "decode waiting for data for 60.0 s"));
    CHECK(Contains(text, "write writing for 42.0 s"));
    CHECK(Contains(text, "queued 0 to decode, 2 to write"));
    CHECK(!Contains(text, "thread CPU"));

    Sample next = blocked;
    next.monotonic_ns += 10'000'000'000;
    next.decode.cpu_ns += 9'000'000'000;
    next.write.activity = ExtractMonitor::kDone;
    text = android::HeartbeatText(blocked, next, 10);
    CHECK(Contains(text, "write done;") && Contains(text, "thread CPU read 0.0 s, decode 9.0 s, write 0.0 s"));
    Sample no_boot = next;
    no_boot.boot_ns = 0;
    CHECK(!Contains(android::HeartbeatText(next, no_boot, 10), "asleep"));

    // CPU interval accounting: wider sample span is explicitly annotated; non-monotonic clocks never underflow.
    const android::CpuInterval normal =
        android::MeasureCpuInterval(1'000'000'000, 10'900'000'000, 100'000'000'000, 110'000'000'000, 10'000'000'000);
    CHECK(normal.valid && normal.cpu_seconds > 9.8 && normal.cpu_seconds < 10.0 && normal.span_seconds > 9.9 &&
          normal.span_seconds < 10.1);
    const android::CpuInterval reversed =
        android::MeasureCpuInterval(5'000'000'000, 1'000'000'000, 100'000'000'000, 110'000'000'000, 10'000'000'000);
    CHECK(reversed.valid && reversed.cpu_seconds == 0.0);
    const android::CpuInterval zero_span = android::MeasureCpuInterval(0, 100, 0, 0, 0);
    CHECK(!zero_span.valid);

    Sample wide_prev = blocked;
    wide_prev.write.cpu_ns = 1'000'000'000;
    wide_prev.write.cpu_sampled_ns = wide_prev.monotonic_ns - 5'100'000'000;
    Sample wide_now = wide_prev;
    wide_now.monotonic_ns += 10'000'000'000;
    wide_now.write.cpu_ns = 15'900'000'000;
    wide_now.write.cpu_sampled_ns = wide_now.monotonic_ns;
    const std::string wide_text = android::HeartbeatText(wide_prev, wide_now, 10);
    CHECK(Contains(wide_text, "write 14.9 s (over 15.1 s)"));

    Sample seq_prev = blocked;
    seq_prev.pipelined = false;
    seq_prev.write.cpu_ns = 2'000'000'000;
    seq_prev.write.cpu_sampled_ns = seq_prev.monotonic_ns;
    Sample seq_now = seq_prev;
    seq_now.monotonic_ns += 10'000'000'000;
    seq_now.write.cpu_ns = 6'500'000'000;
    seq_now.write.cpu_sampled_ns = seq_now.monotonic_ns;
    CHECK(Contains(android::HeartbeatText(seq_prev, seq_now, 10), "thread CPU extract 4.5 s"));
}

void TestStorageBenchmarkAndCleanupSafety() {
    TempDir temp;
    const fs::path game = temp.path / "game";
    fs::create_directories(game / "prepared");
    WriteAll(game / "prepared" / "keep.txt", "untouched");

    // Safe benchmark cleanup path validation rejects empty, dot, parent, repo root, ancestors, .git, .claude and foreign dirs.
    const fs::path repo = fs::weakly_canonical(DCP_SOURCE_DIR);
    CHECK(!android::IsSafeBenchmarkWorkDir({}, game, android::kStorageBenchPrefix));
    CHECK(!android::IsSafeBenchmarkWorkDir(".", game, android::kStorageBenchPrefix));
    CHECK(!android::IsSafeBenchmarkWorkDir("..", game, android::kStorageBenchPrefix));
    CHECK(!android::IsSafeBenchmarkWorkDir(game, game, android::kStorageBenchPrefix));
    CHECK(!android::IsSafeBenchmarkWorkDir(game.parent_path(), game, android::kStorageBenchPrefix));
    CHECK(!android::IsSafeBenchmarkWorkDir(repo, repo.parent_path(), android::kStorageBenchPrefix));
    CHECK(!android::IsSafeBenchmarkWorkDir(repo.parent_path(), repo.parent_path(), android::kStorageBenchPrefix));
    CHECK(!android::IsSafeBenchmarkWorkDir(game / ".git", game, ".git"));
    CHECK(!android::IsSafeBenchmarkWorkDir(game / ".claude", game, ".claude"));
    CHECK(!android::IsSafeBenchmarkWorkDir(game / "prepared", game, android::kStorageBenchPrefix));
    CHECK(!android::RemoveBenchmarkWorkDir(game / "prepared", game, android::kStorageBenchPrefix));
    CHECK(fs::exists(game / "prepared" / "keep.txt"));

    const fs::path valid_bench = game / ".dcp-storage-bench-test-1";
    fs::create_directories(valid_bench / "sub");
    WriteAll(valid_bench / "sub" / "f.bin", "tmp");
    CHECK(android::IsSafeBenchmarkWorkDir(valid_bench, game, android::kStorageBenchPrefix));
    CHECK(android::RemoveBenchmarkWorkDir(valid_bench, game, android::kStorageBenchPrefix));
    CHECK(!fs::exists(valid_bench) && ReadAll(game / "prepared" / "keep.txt") == "untouched");

    // End-to-end bounded storage benchmark in the isolated temp dir.
    android::StorageBenchmarkRequest req;
    req.game_dir = game;
    req.total_bytes = 2ull << 20;
    req.legacy_probe_bytes = 64ull << 10;
    const android::StorageBenchmarkResult res = android::RunStorageBenchmark(req);
    CHECK(res.ok && !res.cancelled);
    CHECK(Contains(res.report, "SHA-256 hashing"));
    CHECK(Contains(res.report, "Direct OS write"));
    CHECK(Contains(res.report, "Installer writer"));
    CHECK(Contains(res.report, "Sequential readback + verify"));
    CHECK(Contains(res.report, "cached ") && Contains(res.report, "durable "));
    CHECK(Contains(res.report, "[verified]"));
    CHECK(ReadAll(game / "prepared" / "keep.txt") == "untouched");
    for (const auto& entry : fs::directory_iterator(game)) {
        CHECK(!Utf8(entry.path().filename()).starts_with(android::kStorageBenchPrefix));
    }

    // Cancellation stops promptly and leaves no residue.
    req.cancelled = [] { return true; };
    const android::StorageBenchmarkResult cancelled = android::RunStorageBenchmark(req);
    CHECK(cancelled.cancelled && !cancelled.ok);
    for (const auto& entry : fs::directory_iterator(game)) {
        CHECK(!Utf8(entry.path().filename()).starts_with(android::kStorageBenchPrefix));
    }
}

void TestPreparedArchives() {
    TempDir temp;
    const fs::path app0 = temp.path / "prepared-copy";
    WriteAll(app0 / "sub" / "orphan.cpk.undo", "record");
    WriteAll(app0 / "DRACRO.CPK", "data");
    CHECK(RestorePatchedArchives(app0).ok());
    CHECK(!fs::exists(app0 / "sub" / "orphan.cpk.undo"));
    CHECK(ReadAll(app0 / "DRACRO.CPK") == "data");
}

void TestInstalledGameInfo() {
    SyntheticBuilds env;
    const fs::path game = env.temp.path / "game";
    CHECK(Contains(android::InstalledGameInfo(game, env.builds), "No game is installed"));
    env.Install(game, kHk100);
    std::string info = android::InstalledGameInfo(game, env.builds);
    CHECK(Contains(info, "* " + std::string(env.builds[kHk100].label)));
    CHECK(Contains(info, "files " + std::string(StateName(GameFileState::kValid))));
    CHECK(Contains(info, "content ID " + std::string(env.builds[kHk100].content_id)));
    CHECK(Contains(info, "boot image: boot.bin"));
    CHECK(Contains(info, "not a runtime target on Android yet"));

    env.Install(game, kUs100);
    info = android::InstalledGameInfo(game, env.builds);
    CHECK(Contains(info, "bring-up target"));
    CHECK(Contains(info, "  " + std::string(env.builds[kHk100].label)));
}

#ifndef _WIN32
void TestDescriptors() {
    SyntheticBuilds env;
    const fs::path game = env.temp.path / "game";
    const GameBuild& eu = env.builds[7];
    const fs::path pkg = env.temp.path / "eu.pkg";
    WriteAll(pkg, MakePackage(LayerSfo(eu, eu.layers[0], "gd"), eu.content_id));

    const int fd = open(pkg.c_str(), O_RDONLY);
    CHECK(fd >= 0);
    Package package;
    CHECK(package.OpenDescriptor(fd, "document").ok());
    CHECK(package.content_id() == eu.content_id);
    CHECK(Contains(package.sfo(), "CUSA10487"));
    const android::InstallOutcome out = Run({}, game, env.builds, false, fd);
    CHECK(out.source.build && std::string_view(out.source.build->region) == eu.region);
    CHECK(Contains(out.report, "source: package test source"));
    close(fd);
    CHECK(fs::exists(pkg));

    int pipe_fds[2];
    CHECK(pipe(pipe_fds) == 0);
    Package streamed;
    const PackageResult refused = streamed.OpenDescriptor(pipe_fds[0], "stream");
    CHECK(!refused.ok() && Contains(refused.detail, "not a seekable file"));
    const android::InstallOutcome stream_out = Run({}, game, env.builds, false, pipe_fds[0]);
    CHECK(!stream_out.ok() && Contains(stream_out.report, "not a seekable file"));
    close(pipe_fds[0]);
    close(pipe_fds[1]);
    CHECK(NoInstallerResidue(game));
}

// A package larger than 4 GiB, as a sparse file: sizes and the header are read with 64-bit offsets.
void TestLargeSparsePackage() {
    TempDir temp;
    const GameBuild& us = SupportedBuilds()[kUs100];
    const fs::path pkg = temp.path / "large.pkg";
    const uint64_t size = (4ull << 30) + 4096;
    WriteAll(pkg, MakePackage(LayerSfo(us, us.layers[0], "gd"), us.content_id, size));
    std::error_code ec;
    fs::resize_file(pkg, size, ec);
    if (ec) {
        std::printf("  skipped: the temporary file system cannot hold a sparse %llu-byte file\n",
                    static_cast<unsigned long long>(size));
        return;
    }
    const int fd = open(pkg.c_str(), O_RDONLY);
    CHECK(fd >= 0);
    Package package;
    const PackageResult opened = package.OpenDescriptor(fd, "large");
    CHECK(opened.ok());
    CHECK(package.content_id() == us.content_id);
    close(fd);
    Package by_path;
    CHECK(by_path.Open(pkg).ok());
}

// The installed layout the Android loader check reads (android/native/game_import.cpp).
void TestLoaderCheckLayout() {
    SyntheticBuilds env;
    const fs::path game = env.temp.path / "game";
    char report[4096];
    CHECK(dcp_game_check(game.c_str(), report, sizeof(report)) == DCP_GAME_MISSING);
    WriteAll(game / "image" / "boot.bin", "earlier layout");
    CHECK(dcp_game_check(game.c_str(), report, sizeof(report)) == DCP_GAME_MISSING);
    CHECK(Contains(report, "earlier Android import layout"));

    const auto supported = SupportedBuilds();
    env.Install(game, kUs100);
    char image[4096];
    CHECK(dcp_game_active_image(game.c_str(), image, sizeof(image)) == 0);
    CHECK(fs::path(image) == BuildPaths(android::RootsOf(game), supported[kUs100]).image_dir);
    // The synthetic executable is not the real one: the check reports it and never accepts it.
    const DcpGameState state = dcp_game_check(game.c_str(), report, sizeof(report));
    CHECK(state == DCP_GAME_UNSUPPORTED || state == DCP_GAME_INVALID);
    CHECK(Contains(report, "installed game: " + std::string(supported[kUs100].label)));
}
#endif

} // namespace
} // namespace dcp

int main() {
    try {
        dcp::TestStages();
        dcp::TestEveryBuildAndLayer();
        dcp::TestUnsupportedSources();
        dcp::TestStoragePlan();
        dcp::TestInvalidPackages();
        dcp::TestFolderCancelAndFailureKeepInstall();
        dcp::TestAlreadyInstalledAndReinstall();
        dcp::TestHeartbeatText();
        dcp::TestStorageBenchmarkAndCleanupSafety();
        dcp::TestPreparedArchives();
        dcp::TestInstalledGameInfo();
        dcp::RunAndroidStorageTests();
#ifndef _WIN32
        dcp::TestDescriptors();
        dcp::TestLargeSparsePackage();
        dcp::TestLoaderCheckLayout();
#else
        std::puts("  skipped on Windows: descriptor, sparse 4 GiB package and loader layout checks (POSIX only)");
#endif
    } catch (const std::exception& e) {
        std::printf("  FAIL exception: %s\n", e.what());
        ++dcp::g_failures;
    }
    std::printf("Android install tests: %d/%d passed\n", dcp::g_checks - dcp::g_failures, dcp::g_checks);
    return dcp::g_failures == 0 ? 0 : 1;
}
