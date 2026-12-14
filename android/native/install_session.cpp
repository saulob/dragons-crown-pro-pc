// SPDX-License-Identifier: GPL-2.0-or-later
#include "install_session.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#include "executable_identity.h"
#include "game_storage.h"
#include "game_profile.h"
#include "pkg_extract.h"

namespace dcp::android {
namespace {

namespace fs = std::filesystem;

std::string Mib(uint64_t bytes) {
    return std::to_string((bytes + (1u << 20) - 1) >> 20) + " MiB";
}

std::string Fixed(double value, int decimals) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.*f", decimals, value);
    return text;
}

std::string Rate(uint64_t bytes, double seconds) {
    return seconds > 0 ? Fixed(double(bytes) / double(1 << 20) / seconds, 1) + " MiB/s" : "n/a";
}

std::string StageTimes(const ExtractStats& stats) {
    return "read " + Fixed(stats.read_seconds, 1) + " s (" + std::to_string(stats.read_calls) + " calls), decrypt " +
           Fixed(stats.decrypt_seconds, 1) + " s, inflate " + Fixed(stats.inflate_seconds, 1) + " s (" +
           std::to_string(stats.deflated_blocks) + " deflated, " + std::to_string(stats.stored_blocks) +
           " stored blocks), write " + Fixed(stats.write_seconds, 1) + " s (syscall " +
           Fixed(stats.write_syscall_seconds, 1) + " s / " + std::to_string(stats.write_syscalls) +
           " syscalls, userspace " + Fixed(stats.write_userspace_seconds, 1) + " s, hash " +
           Fixed(stats.write_hash_seconds, 1) + " s, memcpy " + Fixed(stats.write_memcpy_seconds, 1) +
           " s, flush/sync " + Fixed(stats.write_flush_sync_seconds, 1) + " s, progress " +
           Fixed(stats.write_progress_seconds, 1) + " s, queue wait " + Fixed(stats.write_queue_wait_seconds, 1) +
           " s)";
}

void Accumulate(ExtractStats& to, const ExtractStats& from) {
    to.packed_bytes += from.packed_bytes;
    to.unpacked_bytes += from.unpacked_bytes;
    to.read_calls += from.read_calls;
    to.write_calls += from.write_calls;
    to.write_syscalls += from.write_syscalls;
    to.stored_blocks += from.stored_blocks;
    to.deflated_blocks += from.deflated_blocks;
    to.seconds += from.seconds;
    to.read_seconds += from.read_seconds;
    to.decrypt_seconds += from.decrypt_seconds;
    to.inflate_seconds += from.inflate_seconds;
    to.write_seconds += from.write_seconds;
    to.write_syscall_seconds += from.write_syscall_seconds;
    to.write_userspace_seconds += from.write_userspace_seconds;
    to.write_hash_seconds += from.write_hash_seconds;
    to.write_memcpy_seconds += from.write_memcpy_seconds;
    to.write_flush_sync_seconds += from.write_flush_sync_seconds;
    to.write_queue_wait_seconds += from.write_queue_wait_seconds;
    to.write_progress_seconds += from.write_progress_seconds;
}

#ifdef DCP_ANDROID_INSTALLER_OPT
constexpr const char* kInstallerOpt = DCP_ANDROID_INSTALLER_OPT;
#else
constexpr const char* kInstallerOpt = "the build type's";
#endif

uint64_t Delta(uint64_t later, uint64_t earlier) {
    return later > earlier ? later - earlier : 0;
}

double Sec(uint64_t ns) {
    return double(ns) / 1e9;
}

std::string StageState(const char* name, const HeartbeatSample::StageState& state, uint64_t now_ns) {
    std::string text = std::string(name) + " " + ExtractActivityName(state.activity);
    if (state.activity != ExtractMonitor::kDone && state.activity != ExtractMonitor::kIdle && state.since_ns) {
        text += " for " + Fixed(Sec(Delta(now_ns, state.since_ns)), 1) + " s";
    }
    return text;
}

// Logs from its own thread, so a stalled installer thread cannot stop it; Stop() joins it.
class Heartbeat {
public:
    Heartbeat(double seconds, std::function<void()> beat) : beat_(std::move(beat)) {
        if (seconds <= 0) return;
        period_ = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
        thread_ = std::thread([this] { Run(); });
    }
    ~Heartbeat() { Stop(); }
    Heartbeat(const Heartbeat&) = delete;
    Heartbeat& operator=(const Heartbeat&) = delete;

    void Stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

private:
    void Run() {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!wake_.wait_for(lock, period_, [this] { return stopping_; })) {
            lock.unlock();
            try {
                beat_();
            } catch (...) {
            }
            lock.lock();
        }
    }

    std::function<void()> beat_;
    std::chrono::steady_clock::duration period_{};
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::thread thread_;
};

InstallStatus FromPackageCode(PackageResult::Code code) {
    switch (code) {
    case PackageResult::kNotPackage: return InstallStatus::kNotPackage;
    case PackageResult::kUnsupported: return InstallStatus::kUnsupportedPackage;
    case PackageResult::kIncomplete: return InstallStatus::kIncomplete;
    case PackageResult::kWriteFailed: return InstallStatus::kWriteFailed;
    case PackageResult::kCancelled: return InstallStatus::kCancelled;
    case PackageResult::kOk:
    case PackageResult::kReadFailed: break;
    }
    return InstallStatus::kReadFailed;
}

const char* ProvenanceText(InstallProvenance provenance) {
    switch (provenance) {
    case InstallProvenance::kBasePackage: return "base game";
    case InstallProvenance::kUpdateLayers: return "update laid over the base game";
    case InstallProvenance::kCompletePackage: return "complete package";
    case InstallProvenance::kNone: break;
    }
    return "unknown origin";
}

std::string BuildText(const GameBuild& build) {
    return std::string(build.label) + ", region " + build.region + ", version " + BuildMetadataText(build);
}

std::string ExecutableText(const std::string& sha256, ExecutableMatchKind match, ExecutableFormat format,
                           const std::string& canonical) {
    if (sha256.empty()) return "executable: not read";
    std::string text = "executable: eboot.bin SHA-256 " + sha256;
    if (match == ExecutableMatchKind::kCanonicalFingerprint) {
        text += ", matched by its canonical fingerprint " + canonical + " (" + ExecutableFormatName(format) + ")";
    } else if (match == ExecutableMatchKind::kExactFileSha256) {
        text += ", matches the supported build";
    }
    return text;
}

bool ReadSmallFile(const fs::path& path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return out.size() <= (1u << 20);
}

void Line(std::string& report, const std::string& text) {
    report += text;
    report += '\n';
}

} // namespace

const char* StageName(Stage stage) {
    switch (stage) {
    case Stage::kMetadata: return "Reading game metadata";
    case Stage::kValidate: return "Validating source";
    case Stage::kExtract: return "Extracting or importing files";
    case Stage::kExecutable: return "Preparing executable";
    case Stage::kRuntimeData: return "Generating runtime data";
    case Stage::kVerify: return "Validating installation";
    case Stage::kActivate: return "Activating installation";
    }
    return "Installing";
}

Stage StageOfPhase(std::string_view phase) {
    if (phase.starts_with("Unpacking") || phase.starts_with("Copying")) return Stage::kExtract;
    if (phase.starts_with("Checking the game files")) return Stage::kExecutable;
    if (phase.starts_with("Preparing")) return Stage::kRuntimeData;
    if (phase.starts_with("Verifying")) return Stage::kVerify;
    if (phase.starts_with("Finishing")) return Stage::kActivate;
    return Stage::kValidate;
}

GameRoots RootsOf(const fs::path& game_dir) {
    return storage::RootsFor(storage::Resolve(game_dir));
}

SourceInfo DescribeSfo(const std::string& sfo, std::span<const GameBuild> builds) {
    SourceInfo info;
    info.title = SfoString(sfo, "TITLE");
    info.title_id = SfoString(sfo, "TITLE_ID");
    info.content_id = SfoString(sfo, "CONTENT_ID");
    info.app_ver = SfoString(sfo, "APP_VER");
    info.version = SfoString(sfo, "VERSION");
    info.category = SfoString(sfo, "CATEGORY");
    const GameCheck identity = CheckPackageIdentity(sfo, builds);
    if (identity.state == GameFileState::kValid && identity.build) {
        info.build = identity.build;
        info.update = identity.layer > 0;
    } else {
        info.identity = identity.detail.empty() ? std::string("param.sfo names no supported build") : identity.detail;
    }
    return info;
}

std::string SourceText(const SourceInfo& info) {
    std::string text;
    Line(text, "title: " + (info.title.empty() ? std::string("(none)") : info.title) + " (" + info.title_id + ")");
    Line(text, "content ID: " + info.content_id);
    Line(text, "version: APP_VER " + info.app_ver + ", VERSION " + info.version);
    const std::string kind = info.category == "gd"   ? "base game (gd)"
                             : info.category == "gp" ? "update (gp)"
                                                     : "category " + info.category;
    Line(text, "package kind: " + kind);
    if (info.build) {
        Line(text, "identified as: " + BuildText(*info.build) + (info.update ? ", installed over its base game" : ""));
    } else {
        Line(text, "identified as: not a supported Dragon's Crown Pro build (" + info.identity + ")");
    }
    return text;
}

std::string SourceSummary(const SourceInfo& info) {
    std::string text = info.title.empty() ? std::string("unnamed title") : info.title;
    text += ", " + (info.title_id.empty() ? std::string("no title ID") : info.title_id);
    if (info.build) {
        text += std::string(", ") + info.build->region + ", version " + BuildMetadataText(*info.build);
        if (info.update) text += " (update)";
    } else {
        text += ", APP_VER " + info.app_ver + " (not a supported build)";
    }
    return text;
}

StoragePlan PlanStorage(uint64_t payload_bytes, uint64_t available_bytes) {
    return {payload_bytes ? payload_bytes + kStorageMargin : 0, available_bytes};
}

std::string StorageText(const StoragePlan& plan) {
    if (!plan.required) return "storage: no new game data is written (" + Mib(plan.available) + " free)";
    return "storage: " + Mib(plan.required) + " needed including a " + Mib(kStorageMargin) + " margin, " +
           Mib(plan.available) + " free";
}

std::string RuntimeStatus(const GameBuild* build) {
    if (!build) return "Android runtime: no supported build is installed";
    const PackageLayer& finished = FinishedLayer(*build);
    if (std::string_view(build->title_id) == "CUSA10454" && std::string_view(finished.app_ver) == "01.00") {
        return "Android runtime: the bring-up target build; Loader check validates the image and Boot game runs "
               "the entry point on FEXCore";
    }
    return "Android runtime: installed and loadable by the loader check; running is brought up on CUSA10454 1.00 USA "
           "first, so this build is not a runtime target on Android yet";
}

CpuInterval MeasureCpuInterval(uint64_t prev_cpu_ns, uint64_t now_cpu_ns, uint64_t prev_sample_ns,
                               uint64_t now_sample_ns, uint64_t fallback_span_ns) {
    const uint64_t span_ns = (now_sample_ns && prev_sample_ns && now_sample_ns > prev_sample_ns)
                                 ? (now_sample_ns - prev_sample_ns)
                                 : fallback_span_ns;
    if (span_ns == 0) {
        return {};
    }
    return {Sec(Delta(now_cpu_ns, prev_cpu_ns)), Sec(span_ns), true};
}

HeartbeatSample SampleHeartbeat(int stage, const ExtractMonitor& monitor) {
    HeartbeatSample sample;
    sample.monotonic_ns = ExtractClockNs();
    sample.boot_ns = BootClockNs();
    sample.process_cpu_ns = ProcessCpuNs();
    sample.stage = stage;
    sample.extracting = monitor.running.load();
    sample.pipelined = monitor.pipelined.load();
    sample.written = monitor.written.load();
    const auto copy = [&](const ExtractMonitor::Stage& from, int index, HeartbeatSample::StageState& to) {
        to.activity = from.activity.load(std::memory_order_acquire);
        to.since_ns = from.since_ns.load(std::memory_order_relaxed);
        to.chunks = from.chunks.load(std::memory_order_relaxed);
        uint64_t sampled_at = 0;
        to.cpu_ns = monitor.SampleStageCpuNs(index, &sampled_at);
        to.cpu_sampled_ns = sampled_at;
    };
    copy(monitor.read, 0, sample.read);
    copy(monitor.decode, 1, sample.decode);
    copy(monitor.write, 2, sample.write);
    sample.raw_queued = monitor.raw_queued.load();
    sample.ready_queued = monitor.ready_queued.load();
    return sample;
}

std::string HeartbeatText(const HeartbeatSample& previous, const HeartbeatSample& now, double interval_seconds) {
    const uint64_t wall_ns = Delta(now.monotonic_ns, previous.monotonic_ns);
    const double wall = Sec(wall_ns);
    std::string text = "heartbeat: stage " + std::to_string(now.stage) + "/7, " + Fixed(wall, 1) + " s since the last";
    if (interval_seconds > 0 && wall > interval_seconds * 1.5) text += " (late)";
    if (now.boot_ns && previous.boot_ns) {
        text += ", device asleep " + Fixed(Sec(Delta(Delta(now.boot_ns, previous.boot_ns), wall_ns)), 1) + " s";
    }
    if (now.process_cpu_ns) {
        text += ", process CPU " + Fixed(Sec(Delta(now.process_cpu_ns, previous.process_cpu_ns)), 1) + " s";
    }
    if (!now.extracting) return text;
    text += "; extraction " + Mib(now.written) + " written (" + Rate(Delta(now.written, previous.written), wall) + "), " +
            StageState("read", now.read, now.monotonic_ns) + ", " + StageState("decode", now.decode, now.monotonic_ns) +
            ", " + StageState("write", now.write, now.monotonic_ns) + "; queued " + std::to_string(now.raw_queued) +
            " to decode, " + std::to_string(now.ready_queued) + " to write";
    const auto format_stage_cpu = [&](const HeartbeatSample::StageState& prev_st, const HeartbeatSample::StageState& cur_st) {
        const CpuInterval ci = MeasureCpuInterval(prev_st.cpu_ns, cur_st.cpu_ns, prev_st.cpu_sampled_ns,
                                                  cur_st.cpu_sampled_ns, wall_ns);
        std::string s = Fixed(ci.cpu_seconds, 1) + " s";
        if (ci.valid && wall > 0 && std::abs(ci.span_seconds - wall) > 0.25) {
            s += " (over " + Fixed(ci.span_seconds, 1) + " s)";
        }
        return s;
    };
    if (previous.extracting) {
        if (!now.pipelined && now.write.cpu_ns) {
            text += "; thread CPU extract " + format_stage_cpu(previous.write, now.write);
        } else if (now.read.cpu_ns || now.decode.cpu_ns || now.write.cpu_ns) {
            text += "; thread CPU read " + format_stage_cpu(previous.read, now.read) + ", decode " +
                    format_stage_cpu(previous.decode, now.decode) + ", write " +
                    format_stage_cpu(previous.write, now.write);
        }
    }
    return text;
}

InstallOutcome RunInstall(const InstallRequest& request, const InstallObserver& observer, std::span<const GameBuild> builds) {
    const auto started = std::chrono::steady_clock::now();
    InstallOutcome out;
    const auto log = [&](const std::string& line) {
        if (observer.log) observer.log(line);
    };
    std::atomic<int> current_stage{0};
    ExtractMonitor monitor;
    HeartbeatSample last_beat = SampleHeartbeat(0, monitor);
    Heartbeat heartbeat(request.heartbeat_seconds, [&] {
        const HeartbeatSample now = SampleHeartbeat(current_stage.load(), monitor);
        log(HeartbeatText(last_beat, now, request.heartbeat_seconds));
        last_beat = now;
    });
    const auto stage = [&](Stage s, const std::string& phase) {
        current_stage = int(s);
        if (observer.stage) observer.stage(s, phase);
        log("stage " + std::to_string(int(s)) + "/7: " + StageName(s) + (phase.empty() ? "" : " (" + phase + ")"));
    };
    const auto finish = [&](InstallStatus status, const std::string& reason) {
        out.status = status;
        const InstallMessage message = DescribeInstall(status);
        Line(out.report, "install failed: " + message.title + ". " + message.text);
        if (!reason.empty()) Line(out.report, "reason: " + reason);
        return out;
    };

    stage(Stage::kMetadata, "");
    std::error_code ec;
    const bool folder = request.fd < 0 && fs::is_directory(request.source, ec);
    uint64_t payload = 0;
    std::string sfo;
    if (folder) {
        Line(out.report, std::string("source: ") + (request.prepared ? "prepared game folder " : "game folder ") +
                             request.name);
        if (!ReadSmallFile(request.source / "sce_sys" / "param.sfo", sfo)) {
            return finish(InstallStatus::kNotGameFolder, "the folder has no readable sce_sys/param.sfo");
        }
        if (request.prepared) {
            stage(Stage::kValidate, "Restoring the original archives...");
            if (const InstallResult restored = RestorePatchedArchives(request.source); !restored.ok()) {
                return finish(restored.status, restored.detail);
            }
        }
    } else {
        Line(out.report, "source: package " + request.name);
        Package package;
#ifndef _WIN32
        const PackageResult opened = request.fd >= 0 ? package.OpenDescriptor(request.fd, request.name)
                                                     : package.Open(request.source);
#else
        const PackageResult opened = package.Open(request.source);
#endif
        if (!opened.ok()) {
            return finish(FromPackageCode(opened.code), opened.detail);
        }
        sfo = package.sfo();
        Line(out.report, "package content ID: " + package.content_id());
        out.source = DescribeSfo(sfo, builds);
        if (out.source.build) {
            if (const PackageResult loaded = package.LoadFiles(); loaded.ok()) {
                payload = package.total_bytes();
                Line(out.report, "package files: " + std::to_string(package.file_count()) + ", " + Mib(payload) +
                                     " unpacked (fake package, decrypted with the public fake-package keys)");
            } else {
                Line(out.report, "package files: not readable (" + loaded.detail + ")");
            }
        }
    }
    if (folder) out.source = DescribeSfo(sfo, builds);
    out.report += SourceText(out.source);
    if (observer.source) observer.source(out.source);

    const storage::Location location = storage::Resolve(request.game_dir);
    if (!location.available()) {
        return finish(InstallStatus::kWriteFailed, "game storage unavailable: " + location.reason);
    }
    const GameRoots roots = storage::RootsFor(location);
    fs::create_directories(roots.prepared, ec);
    fs::create_directories(roots.image, ec);
    const fs::space_info space = fs::space(roots.prepared.parent_path(), ec);
    const StoragePlan plan = PlanStorage(payload, ec ? 0 : space.available);
    Line(out.report, StorageText(plan));
    log(out.report);
    if (!ec && !plan.enough()) {
        return finish(InstallStatus::kNoSpace, StorageText(plan));
    }

    InstallHooks hooks;
    hooks.phase = [&](const char* phase) { stage(StageOfPhase(phase), phase); };
    hooks.file = observer.file;
    hooks.replace_active = request.reinstall;
    hooks.extract.pipelined = request.pipelined;
    hooks.extract.writer_mode = ExtractWriterMode::kDirect;
    hooks.extract.monitor = &monitor;
    ExtractStats extracted, last_interval;
    hooks.extract.file_done = [&](const ExtractStats& file) {
        Accumulate(extracted, file);
        if (file.unpacked_bytes < (1u << 20)) return;
        log("extract file: " + file.path + ", " + Mib(file.packed_bytes) + " read, " + Mib(file.unpacked_bytes) +
            " written in " + Fixed(file.seconds, 1) + " s (" + Rate(file.unpacked_bytes, file.seconds) + "); " +
            StageTimes(file));
    };
    hooks.extract.interval = [&](const ExtractStats& totals) {
        const double window = totals.seconds - last_interval.seconds;
        log("extract: " + Mib(totals.unpacked_bytes) + " written in " + Fixed(totals.seconds, 0) + " s, average " +
            Rate(totals.unpacked_bytes, totals.seconds) + ", last interval " +
            Rate(totals.unpacked_bytes - last_interval.unpacked_bytes, window) + "; " + StageTimes(totals));
        last_interval = totals;
    };
    const std::string extraction =
        hooks.extract.pipelined
            ? "pipelined in " + std::to_string(kExtractThreads) + " threads (read, decrypt and inflate, write) with " +
                  std::to_string(kExtractSlotsInFlight) + " buffers of " + Mib(kExtractChunkBytes)
            : "sequential in one thread with a buffer of " + Mib(kExtractChunkBytes);
    log("install environment: " + request.environment + "; " + (request.reinstall ? "reinstall (full extraction)" : "install") +
        "; extraction " + extraction + ", direct OS writer, AES-XTS in 64 KiB slices, one reused inflate stream; extraction code " +
        (ExtractCompiledOptimized() ? "optimized" : "NOT optimized") + " (installer sources " + kInstallerOpt +
        "); heartbeat " + (request.heartbeat_seconds > 0 ? "every " + Fixed(request.heartbeat_seconds, 0) + " s" : "off"));
    int logged_tenth = -1;
    hooks.progress = [&](uint64_t done, uint64_t total) {
        if (total) {
            const int tenth = int(done * 10 / total);
            if (tenth > logged_tenth) {
                logged_tenth = tenth;
                log("progress: " + std::to_string(tenth * 10) + "% (" + Mib(done) + " of " + Mib(total) + ")");
            }
        }
        return !observer.progress || observer.progress(done, total);
    };
#ifndef _WIN32
    const InstallResult result = request.fd >= 0
                                     ? InstallPackageDescriptor(request.fd, request.name, roots, hooks, builds)
                                     : InstallGame(request.source, roots, hooks, builds);
#else
    const InstallResult result = InstallGame(request.source, roots, hooks, builds);
#endif
    heartbeat.Stop();
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    char duration[64];
    std::snprintf(duration, sizeof(duration), "duration: %.1f s", seconds);

    if (extracted.unpacked_bytes) {
        Line(out.report, "extraction: " + Mib(extracted.packed_bytes) + " read, " + Mib(extracted.unpacked_bytes) +
                             " written, " + Rate(extracted.unpacked_bytes, extracted.seconds) + " over the file times; " +
                             StageTimes(extracted));
    }
    out.status = result.status;
    if (result.ok()) {
        const char* note = result.status == InstallStatus::kUpToDate    ? " (already installed)"
                           : result.status == InstallStatus::kActivated ? " (activated the installed build)"
                                                                        : "";
        Line(out.report, std::string("installed: ") + (result.build ? BuildText(*result.build) : result.detail) + note);
        if (result.status == InstallStatus::kInstalled) {
            Line(out.report, "files: " + std::to_string(result.files) + " (" + std::to_string(result.linked) +
                                 " linked), " + Mib(result.bytes));
            Line(out.report, ExecutableText(result.eboot_sha256, result.executable_match, result.executable_format,
                                            result.eboot_canonical_sha256));
        }
        for (const std::string& line : result.language_report) Line(out.report, "language resources, " + line);
        for (const std::string& line : result.site_report) Line(out.report, line);
        // An up-to-date result names its build only in `detail`: the package's own build is the installed one.
        Line(out.report, RuntimeStatus(result.build ? result.build : out.source.build));
    } else if (result.status == InstallStatus::kCancelled) {
        Line(out.report, "install cancelled; the previous installation is unchanged and the staging folders were removed");
    } else {
        const InstallMessage message = DescribeInstall(result.status);
        Line(out.report, "install failed: " + message.title + ". " + message.text);
        if (result.recognized) {
            Line(out.report, std::string(result.recognized->label) +
                                 " was recognized, but this executable variant is not supported yet");
        }
        if (!result.detail.empty()) Line(out.report, "reason: " + result.detail);
        for (const std::string& line : result.diagnostics) Line(out.report, line);
        Line(out.report, "the previous installation is unchanged");
    }
    Line(out.report, duration);
    return out;
}

namespace {

uint64_t FolderBytes(const fs::path& dir) {
    uint64_t bytes = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) bytes += it->file_size(ec);
    }
    return bytes;
}

} // namespace

SourceAnalysis AnalyzeSfo(const std::string& sfo, const GameRoots& roots, std::span<const GameBuild> builds) {
    SourceAnalysis analysis;
    analysis.info = DescribeSfo(sfo, builds);
    if (!analysis.info.build) {
        analysis.error = analysis.info.identity;
        return analysis;
    }
    analysis.ok = true;
    for (const InstalledBuild& entry : InstalledBuilds(roots, builds)) {
        if (std::string_view(entry.build->title_id) != analysis.info.build->title_id) continue;
        analysis.title_installed = true;
        if (entry.build->layers.size() == 1 && entry.has_image) {
            analysis.base_installed = true;
            analysis.base_bytes = FolderBytes(BuildPaths(roots, *entry.build).app0);
        }
        if (entry.build == analysis.info.build && entry.has_image &&
            CheckGameFiles(BuildPaths(roots, *entry.build), builds, true).state == GameFileState::kValid) {
            analysis.installed = true;
        }
    }
    return analysis;
}

SourceAnalysis AnalyzePackage(int fd, const fs::path& path, const GameRoots& roots, std::span<const GameBuild> builds) {
    Package package;
#ifndef _WIN32
    const PackageResult opened = fd >= 0 ? package.OpenDescriptor(fd, "selected package") : package.Open(path);
#else
    (void)fd;
    const PackageResult opened = package.Open(path);
#endif
    if (!opened.ok()) {
        SourceAnalysis failed;
        failed.error = opened.detail.empty() ? std::string(DescribeInstall(FromPackageCode(opened.code)).title)
                                             : opened.detail;
        return failed;
    }
    SourceAnalysis analysis = AnalyzeSfo(package.sfo(), roots, builds);
    if (!analysis.ok) return analysis;
    if (const PackageResult loaded = package.LoadFiles(); !loaded.ok()) {
        analysis.ok = false;
        analysis.error = loaded.detail.empty() ? std::string(DescribeInstall(FromPackageCode(loaded.code)).title)
                                               : loaded.detail;
        return analysis;
    }
    analysis.payload = package.total_bytes();
    analysis.files = package.file_count();
    for (const PackageFile& file : package.Files()) analysis.largest_file = std::max(analysis.largest_file, file.size);
    return analysis;
}

std::string InstalledGameInfo(const fs::path& game_dir, std::span<const GameBuild> builds) {
    const GameRoots roots = RootsOf(game_dir);
    const std::vector<InstalledBuild> installed = InstalledBuilds(roots, builds);
    std::string text;
    if (installed.empty()) {
        Line(text, "No game is installed. Use Import PKG, Import Game Folder or Import Prepared Game.");
        return text;
    }
    Line(text, "installed builds:");
    for (const InstalledBuild& entry : installed) {
        Line(text, std::string(entry.active ? "* " : "  ") + BuildText(*entry.build) + ", " +
                       ProvenanceText(entry.provenance) + (entry.has_image ? "" : ", no boot image"));
    }
    const GamePaths active = ActiveBuildPaths(roots, builds);
    const GameCheck check = CheckGameFiles(active, builds, true);
    Line(text, std::string("active build: ") + (check.build ? BuildText(*check.build) : std::string("none")) +
                   ", files " + StateName(check.state));
    if (check.build) {
        Line(text, std::string("title ID ") + check.build->title_id + ", content ID " + check.build->content_id);
    }
    if (!check.detail.empty()) Line(text, "detail: " + check.detail);
    Line(text, ExecutableText(check.eboot_sha256, check.executable_match, check.executable_format,
                              check.eboot_canonical_sha256));
    std::error_code ec;
    const uint64_t boot = fs::file_size(active.image_dir / "boot.bin", ec);
    Line(text, ec ? std::string("boot image: missing") : "boot image: boot.bin " + Mib(boot));
    Line(text, RuntimeStatus(check.state == GameFileState::kValid ? check.build : nullptr));
    return text;
}

} // namespace dcp::android
