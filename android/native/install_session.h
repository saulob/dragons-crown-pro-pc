// The Android game installation: the desktop installer (launcher/game_install.cpp) run on a package document's
// descriptor or on a copied game folder, with its phases reported as the launcher's seven stages, a storage check
// before anything is written, and the result described for the session log. Plain C++, so desktop tests build it.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>

#include "game_files.h"
#include "game_install.h"

namespace dcp::android {

enum class Stage {
    kMetadata = 1,
    kValidate,
    kExtract,
    kExecutable,
    kRuntimeData,
    kVerify,
    kActivate,
};

const char* StageName(Stage stage);
// The stage a phase of the desktop installer belongs to.
Stage StageOfPhase(std::string_view phase);

// The desktop layout, prepared/<build> and image/<build>, at the active Game Storage location (game_storage.h); the
// app's game folder itself on internal storage.
GameRoots RootsOf(const std::filesystem::path& game_dir);

struct SourceInfo {
    std::string title, title_id, content_id, app_ver, version, category;
    const GameBuild* build = nullptr; // the supported build the source is a layer of
    bool update = false;              // an update laid over its base game
    std::string identity;             // why the source is not a supported build, when it is not
};

SourceInfo DescribeSfo(const std::string& sfo, std::span<const GameBuild> builds = SupportedBuilds());
std::string SourceText(const SourceInfo& info);
// "Dragon's Crown Pro, CUSA10454, USA, version 1.00" for the progress display.
std::string SourceSummary(const SourceInfo& info);

// What a source is, read before anything is written, for the Install Game confirmation.
struct SourceAnalysis {
    bool ok = false;
    std::string error;
    SourceInfo info;
    uint64_t payload = 0, largest_file = 0;
    size_t files = 0;
    bool installed = false;      // this build is installed and ready at `roots`
    bool base_installed = false; // its base game is installed at `roots`
    bool title_installed = false; // any build of its title is (a complete package takes an update too)
    uint64_t base_bytes = 0;
};
SourceAnalysis AnalyzeSfo(const std::string& sfo, const GameRoots& roots, std::span<const GameBuild> builds = SupportedBuilds());
// A package's metadata and file table, read through `fd` (POSIX) or `path`; nothing is unpacked.
SourceAnalysis AnalyzePackage(int fd, const std::filesystem::path& path, const GameRoots& roots,
                              std::span<const GameBuild> builds = SupportedBuilds());

// Free space needed before installing: the data written plus the installer's margin. Folder sources are copied into
// the app first and hard-linked from there, so the copy is the only data written.
struct StoragePlan {
    uint64_t required = 0;
    uint64_t available = 0;
    bool enough() const { return available >= required; }
};
inline constexpr uint64_t kStorageMargin = 256ull << 20;
StoragePlan PlanStorage(uint64_t payload_bytes, uint64_t available_bytes);
std::string StorageText(const StoragePlan& plan);

// Whether the Android package can run an installed build yet: loading is the same for every build, running is not.
std::string RuntimeStatus(const GameBuild* build);

struct InstallRequest {
    int fd = -1;                     // a package document's descriptor (POSIX only), read without reopening it
    std::string name;                // the source's display name, for messages and the preparation marker
    std::filesystem::path source;    // a package file or a game folder, when there is no descriptor
    std::filesystem::path game_dir;  // the app's game folder
    bool prepared = false;           // the folder is a copy of another installation's prepared build
    // Reinstall: the package is installed in full even when its build is the active, ready one (the desktop launcher's
    // Reinstall game). The installed build stays until the new one is staged and verified.
    bool reinstall = false;
    bool pipelined = true;           // three-thread pipeline (true) or single-thread sequential fallback (false)
    std::string environment;         // the build, the crypto backend and the like, for the install log
    double heartbeat_seconds = 0;    // a heartbeat line this often from its own thread; 0 for none
};

struct CpuInterval {
    double cpu_seconds = 0;
    double span_seconds = 0;
    bool valid = false;
};
CpuInterval MeasureCpuInterval(uint64_t prev_cpu_ns, uint64_t now_cpu_ns, uint64_t prev_sample_ns,
                               uint64_t now_sample_ns, uint64_t fallback_span_ns);

// One reading for the install heartbeat. Clocks in nanoseconds; boot_ns also counts the time the device slept and is
// 0 where the system has no such clock.
struct HeartbeatSample {
    uint64_t monotonic_ns = 0, boot_ns = 0, process_cpu_ns = 0;
    int stage = 0;
    bool extracting = false;
    bool pipelined = true;
    uint64_t written = 0;
    struct StageState {
        int activity = ExtractMonitor::kIdle;
        uint64_t since_ns = 0, cpu_ns = 0, cpu_sampled_ns = 0, chunks = 0;
    } read, decode, write;
    int raw_queued = 0, ready_queued = 0;
};
HeartbeatSample SampleHeartbeat(int stage, const ExtractMonitor& monitor);
// "heartbeat: ..." for the interval from `previous` to `now`.
std::string HeartbeatText(const HeartbeatSample& previous, const HeartbeatSample& now, double interval_seconds);

struct InstallObserver {
    std::function<void(Stage stage, const std::string& phase)> stage;
    std::function<void(const SourceInfo& source)> source;
    std::function<void(const std::string& file)> file;
    std::function<bool(uint64_t done, uint64_t total)> progress; // false cancels
    std::function<void(const std::string& line)> log;
};

struct InstallOutcome {
    InstallStatus status = InstallStatus::kInstalled;
    SourceInfo source;
    std::string report;
    bool ok() const {
        return status == InstallStatus::kInstalled || status == InstallStatus::kActivated ||
               status == InstallStatus::kUpToDate;
    }
};

InstallOutcome RunInstall(const InstallRequest& request, const InstallObserver& observer,
                          std::span<const GameBuild> builds = SupportedBuilds());

// The installed builds, the active one's readiness and whether Android can run it.
std::string InstalledGameInfo(const std::filesystem::path& game_dir, std::span<const GameBuild> builds = SupportedBuilds());

} // namespace dcp::android
