#include "headless_boot.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <streambuf>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "cpk_patch.h"
#include "dcpgpu.h"
#include "discord_core.h"
#include "runtime_log.h"
#include "startup_phase.h"
#include "utf8.h"
#include "voice_hooks.h"

extern "C" { // runtime.h has no C++ linkage block
void runtime_file_set_trace_read_observer(void (*observe)(const char* guest, uint64_t offset, uint64_t size));
void runtime_file_counts(size_t* opens_out, size_t* reads_out, uint64_t* bytes_read_out, size_t* missing_out);
uint64_t runtime_file_read_failures(void);
typedef struct {
    uint64_t offset, size;
    const void* data;
} RuntimeFilePatch;
int runtime_file_overlay(const char* guest, uint64_t length, const RuntimeFilePatch* patches, size_t count);
void runtime_thread_counts(size_t* created_out, size_t* exited_out, size_t* active_out);
void runtime_thread_track_waits(int enabled);
void runtime_thread_report_waits(const char* prefix, uintptr_t guest_base, uint64_t guest_size);
}

namespace {

using dcp::discord::Area;
using dcp::discord::AreaIndex;

constexpr unsigned kAcquireLines = 200;
constexpr unsigned kReadLines = 300;
// The resource manager's count of loads in flight; the boot steps wait for it to reach 0.
constexpr uint64_t kPendingLoadsOffset = 0x78;
constexpr int kTimeoutExitCode = 3;
// The title scene must keep running after its creation: one second of frames.
constexpr uint64_t kTitleFrames = 60;

const char* g_prefix = "Boot trace";
std::atomic<uintptr_t> g_base{0};
std::atomic<uint64_t> g_size{0};
std::atomic<int64_t> g_start_ms{0};
std::atomic<const AreaIndex*> g_areas{nullptr};
std::atomic<unsigned> g_acquires{0};
std::atomic<uint64_t> g_manager{0};
std::atomic<int64_t> g_last_acquire_ms{0};
std::atomic<const Area*> g_last_area{nullptr};
std::atomic<uint64_t> g_last_read_offset{0};
std::atomic<uint64_t> g_last_read_size{0};
std::atomic<int64_t> g_last_read_ms{0};
std::atomic<int64_t> g_system_text_ms{0};
std::atomic<unsigned> g_read_lines{0};
// A windowed boot prints nothing while it runs: only the report, and only if the title never comes.
std::atomic<bool> g_quiet{false};

// Guest threads may still call in while the process exits: nothing below is ever freed.
std::mutex& Lock() {
    static auto* lock = new std::mutex;
    return *lock;
}
char g_last_name[128];
char g_last_guest[256];
std::unordered_set<std::string>& Seen() {
    static auto* seen = new std::unordered_set<std::string>;
    return *seen;
}

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

long long Elapsed(int64_t at) {
    return static_cast<long long>(at - g_start_ms.load(std::memory_order_relaxed));
}

bool IsSystemText(const std::string& path) {
    std::string lower = path;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lower.find("systemmsg") != std::string::npos;
}

void ObserveAcquire(const char* name, uint64_t manager) {
    const unsigned count = g_acquires.fetch_add(1, std::memory_order_relaxed) + 1;
    const int64_t now = NowMs();
    g_manager.store(manager, std::memory_order_relaxed);
    g_last_acquire_ms.store(now, std::memory_order_relaxed);
    {
        std::lock_guard guard(Lock());
        std::snprintf(g_last_name, sizeof(g_last_name), "%.120s", name);
    }
    if (count <= kAcquireLines && !g_quiet.load(std::memory_order_relaxed)) std::printf("%s: acquire #%u %.120s at %lld ms\n", g_prefix, count, name, Elapsed(now));
}

// The first read of each archive entry (or of each loose file), in the order the game reads them.
void ObserveRead(const char* guest, uint64_t offset, uint64_t size) noexcept {
    const AreaIndex* areas = g_areas.load(std::memory_order_acquire);
    const Area* area = areas ? areas->Find(guest, offset, size) : nullptr;
    const int64_t now = NowMs();
    g_last_area.store(area, std::memory_order_relaxed);
    g_last_read_offset.store(offset, std::memory_order_relaxed);
    g_last_read_size.store(size, std::memory_order_relaxed);
    g_last_read_ms.store(now, std::memory_order_relaxed);
    try {
        std::lock_guard guard(Lock());
        std::snprintf(g_last_guest, sizeof(g_last_guest), "%s", guest);
        if (g_quiet.load(std::memory_order_relaxed)) return;
        const std::string key = area ? area->path : std::string(guest);
        if (!Seen().insert(key).second) return;
        if (IsSystemText(key)) {
            int64_t none = 0;
            g_system_text_ms.compare_exchange_strong(none, now, std::memory_order_relaxed);
        }
        if (g_read_lines.fetch_add(1, std::memory_order_relaxed) >= kReadLines) return;
        if (area)
            std::printf("%s: read %s (%s +0x%llx) at %lld ms\n", g_prefix, area->path.c_str(), guest,
                        static_cast<unsigned long long>(offset), Elapsed(now));
        else
            std::printf("%s: read %s +0x%llx at %lld ms\n", g_prefix, guest, static_cast<unsigned long long>(offset),
                        Elapsed(now));
    } catch (...) {
    }
}

std::string Utf8Name(const std::filesystem::path& path) {
    const std::u8string name = path.filename().u8string();
    return {name.begin(), name.end()};
}

// The archives served as before their block patch, by file name: indexed as the guest sees them.
std::map<std::string, const dcp::OriginalArchiveView*>& OriginalViews() {
    static auto* views = new std::map<std::string, const dcp::OriginalArchiveView*>;
    return *views;
}

// The original view as a seekable stream: the host bytes cut to its length, its table and header on top.
class OriginalViewBuffer : public std::streambuf {
public:
    OriginalViewBuffer(const std::filesystem::path& file, const dcp::OriginalArchiveView& view)
        : file_(file, std::ios::binary), view_(view) {}
    bool good() const { return file_.good(); }

protected:
    int_type underflow() override {
        if (gptr() < egptr()) return traits_type::to_int_type(*gptr());
        if (next_ >= view_.length) return traits_type::eof();
        const uint64_t count = std::min<uint64_t>(sizeof(chunk_), view_.length - next_);
        std::memset(chunk_, 0, sizeof(chunk_));
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(next_));
        file_.read(chunk_, static_cast<std::streamsize>(count));
        Lay(view_.toc_pos, view_.toc, count);
        Lay(view_.header_pos, view_.header, count);
        setg(chunk_, chunk_, chunk_ + count);
        next_ += count;
        return traits_type::to_int_type(*gptr());
    }
    pos_type seekoff(off_type offset, std::ios_base::seekdir dir, std::ios_base::openmode) override {
        const int64_t here = static_cast<int64_t>(next_) - (egptr() - gptr());
        const int64_t base = dir == std::ios_base::beg ? 0 : dir == std::ios_base::cur ? here : static_cast<int64_t>(view_.length);
        const int64_t target = base + offset;
        if (target < 0 || static_cast<uint64_t>(target) > view_.length) return pos_type(off_type(-1));
        setg(nullptr, nullptr, nullptr);
        next_ = static_cast<uint64_t>(target);
        return pos_type(target);
    }
    pos_type seekpos(pos_type position, std::ios_base::openmode mode) override {
        return seekoff(off_type(position), std::ios_base::beg, mode);
    }

private:
    void Lay(uint64_t at, const std::vector<uint8_t>& bytes, uint64_t count) {
        const uint64_t lo = std::max(at, next_), hi = std::min(at + bytes.size(), next_ + count);
        if (lo < hi) std::memcpy(chunk_ + (lo - next_), bytes.data() + (lo - at), hi - lo);
    }

    std::ifstream file_;
    const dcp::OriginalArchiveView& view_;
    uint64_t next_ = 0;
    char chunk_[64 * 1024];
};

bool OpenAsServed(dcp::CpkArchive& archive, const std::filesystem::path& path, std::string* error) {
    const auto found = OriginalViews().find(Utf8Name(path));
    if (found == OriginalViews().end()) return archive.Open(path, error);
    OriginalViewBuffer buffer(path, *found->second);
    std::istream in(&buffer);
    return buffer.good() && archive.OpenStream(in, error);
}

std::vector<std::filesystem::path> Archives(const char* app0) {
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dcp::PathFromUtf8(app0), ec), end; !ec && it != end; it.increment(ec)) {
        std::string extension = Utf8Name(it->path().extension());
        for (char& c : extension) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (extension == ".CPK") found.push_back(it->path());
    }
    return found;
}

void IndexArchives(const char* app0) {
    auto areas = std::make_unique<AreaIndex>();
    for (const std::filesystem::path& path : Archives(app0)) {
        dcp::CpkArchive archive;
        std::string error;
        if (!OpenAsServed(archive, path, &error)) {
            std::printf("%s: archive %s not indexed: %s\n", g_prefix, Utf8Name(path).c_str(), error.c_str());
            continue;
        }
        const std::string name = Utf8Name(path);
        for (const dcp::CpkEntry& entry : archive.entries()) areas->Add(name, entry.offset, entry.size, -1, entry.path);
        std::printf("%s: archive %s indexed, %zu entries\n", g_prefix, name.c_str(), archive.entries().size());
    }
    areas->Seal();
    g_areas.store(areas.release(), std::memory_order_release);
}

void ReportMilestones() {
    for (int i = 0; i < DCP_MILESTONE_COUNT; ++i) {
        const auto milestone = static_cast<DcpStartupMilestone>(i);
        const long long at = dcp_startup_milestone_ms(milestone);
        if (at >= 0) std::printf("%s: milestone %s at %lld ms\n", g_prefix, dcp_startup_milestone_name(milestone), at);
        else std::printf("%s: milestone %s not reached\n", g_prefix, dcp_startup_milestone_name(milestone));
    }
    if (g_quiet.load(std::memory_order_relaxed)) return; // no archive index, so no entry names to look for
    const int64_t system_text = g_system_text_ms.load(std::memory_order_relaxed);
    if (system_text) std::printf("%s: milestone system_text_read at %lld ms\n", g_prefix, Elapsed(system_text));
    else std::printf("%s: milestone system_text_read not reached\n", g_prefix);
}

uint64_t Flips() {
    DcpHeadlessStats gpu{};
    dcpgpu_headless_stats(&gpu);
    return gpu.flips;
}

void StopStallWatch() {
    runtime_file_set_trace_read_observer(nullptr);
    voice_hooks_set_acquire_observer(nullptr);
    runtime_thread_track_waits(0);
}

void ReportStall() {
    if (dcp_startup_milestone_ms(DCP_MILESTONE_TITLE) < 0) boot_trace_report("window closed before the title");
}

[[noreturn]] void Finish(int code) {
    std::fflush(stdout);
    if (code == 0) runtime_log_mark_clean_exit();
    runtime_log_finalize();
    runtime_log_flush();
    std::_Exit(code);
}

} // namespace

extern "C" void boot_trace_start(const char* prefix, const char* app0, const void* image, uint64_t size) {
    g_prefix = prefix;
    g_base.store(reinterpret_cast<uintptr_t>(image), std::memory_order_relaxed);
    g_size.store(size, std::memory_order_relaxed);
    g_start_ms.store(NowMs(), std::memory_order_relaxed);
    try {
        if (app0) IndexArchives(app0);
    } catch (...) {
        std::printf("%s: the archives could not be indexed\n", g_prefix);
    }
    runtime_file_set_trace_read_observer(ObserveRead);
    voice_hooks_set_acquire_observer(ObserveAcquire);
    runtime_thread_track_waits(1);
    std::printf("%s: trace on\n", g_prefix);
}

extern "C" void boot_trace_report(const char* why) {
    const int64_t now = NowMs();
    std::printf("%s: report (%s) %lld ms after the guest entry, phase %s\n", g_prefix, why, Elapsed(now),
                dcp_startup_phase_current());
    ReportMilestones();
    size_t opens = 0, reads = 0, missing = 0;
    uint64_t bytes = 0;
    runtime_file_counts(&opens, &reads, &bytes, &missing);
    std::printf("%s: files opened=%zu reads=%zu bytes=%llu not_found=%zu read_failures=%llu\n", g_prefix, opens, reads,
                static_cast<unsigned long long>(bytes), missing,
                static_cast<unsigned long long>(runtime_file_read_failures()));
    const int64_t read_ms = g_last_read_ms.load(std::memory_order_relaxed);
    const Area* area = g_last_area.load(std::memory_order_relaxed);
    char last_guest[sizeof(g_last_guest)];
    char last_name[sizeof(g_last_name)];
    {
        std::lock_guard guard(Lock());
        std::memcpy(last_guest, g_last_guest, sizeof(last_guest));
        std::memcpy(last_name, g_last_name, sizeof(last_name));
    }
    if (read_ms)
        std::printf("%s: last read %s +0x%llx size %llu, %lld ms ago\n", g_prefix, area ? area->path.c_str() : last_guest,
                    static_cast<unsigned long long>(g_last_read_offset.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_last_read_size.load(std::memory_order_relaxed)),
                    static_cast<long long>(now - read_ms));
    const uint64_t manager = g_manager.load(std::memory_order_relaxed);
    const unsigned acquires = g_acquires.load(std::memory_order_relaxed);
    if (acquires && manager) {
        int32_t pending = 0;
        std::memcpy(&pending, reinterpret_cast<const void*>(manager + kPendingLoadsOffset), sizeof(pending));
        std::printf("%s: %u resources asked for, last %s %lld ms ago, loads in flight %d\n", g_prefix, acquires, last_name,
                    static_cast<long long>(now - g_last_acquire_ms.load(std::memory_order_relaxed)), pending);
    } else {
        std::printf("%s: resource requests not observed (the acquire hook comes with Voice Language only)\n", g_prefix);
    }
    DcpHeadlessStats gpu{};
    dcpgpu_headless_stats(&gpu);
    std::printf("%s: renderer flips=%llu blank=%llu draws=%llu dispatches=%llu display %ux%u\n", g_prefix,
                static_cast<unsigned long long>(gpu.flips), static_cast<unsigned long long>(gpu.blank_flips),
                static_cast<unsigned long long>(gpu.draws), static_cast<unsigned long long>(gpu.dispatches), gpu.width,
                gpu.height);
    size_t created = 0, exited = 0, active = 0;
    runtime_thread_counts(&created, &exited, &active);
    std::printf("%s: guest threads created=%zu exited=%zu active=%zu\n", g_prefix, created, exited, active);
    runtime_thread_report_waits(g_prefix, g_base.load(std::memory_order_relaxed), g_size.load(std::memory_order_relaxed));
    std::fflush(stdout);
}

extern "C" void startup_stall_watch(const void* image, uint64_t size) {
    g_prefix = "Startup stall";
    g_quiet.store(true, std::memory_order_relaxed);
    g_base.store(reinterpret_cast<uintptr_t>(image), std::memory_order_relaxed);
    g_size.store(size, std::memory_order_relaxed);
    g_start_ms.store(NowMs(), std::memory_order_relaxed);
    dcp_startup_set_title_observer(StopStallWatch);
    dcp_startup_set_exit_report(ReportStall);
    runtime_file_set_trace_read_observer(ObserveRead);
    voice_hooks_set_acquire_observer(ObserveAcquire);
    runtime_thread_track_waits(1);
}

extern "C" void headless_boot_watch(unsigned timeout_seconds) {
    std::thread([timeout_seconds] {
        const int64_t deadline = NowMs() + static_cast<int64_t>(timeout_seconds) * 1000;
        while (dcp_startup_milestone_ms(DCP_MILESTONE_TITLE) < 0) {
            if (NowMs() >= deadline) {
                boot_trace_report("timeout");
                std::printf("Headless boot: FAIL title not reached within %u s\n", timeout_seconds);
                Finish(kTimeoutExitCode);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        const uint64_t at_title = Flips();
        while (Flips() < at_title + kTitleFrames) {
            if (NowMs() >= deadline) {
                boot_trace_report("timeout after the title");
                std::printf("Headless boot: FAIL title created, %llu of %llu frames followed within %u s\n",
                            static_cast<unsigned long long>(Flips() - at_title),
                            static_cast<unsigned long long>(kTitleFrames), timeout_seconds);
                Finish(kTimeoutExitCode);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        boot_trace_report("title");
        std::printf("Headless boot: PASS title reached, %llu frames after it\n", static_cast<unsigned long long>(Flips() - at_title));
        Finish(0);
    }).detach();
}

extern "C" int headless_boot_original_archives(const char* app0, char* error, size_t error_size) {
    int served = 0;
    for (const std::filesystem::path& path : Archives(app0)) {
        if (dcp::ArchiveState(path) != dcp::ArchivePatchState::kPatched) continue;
        const std::string name = Utf8Name(path);
        // Borrowed by the overlay for the rest of the process.
        auto* view = new dcp::OriginalArchiveView;
        std::string problem;
        if (!dcp::ReadOriginalArchiveView(path, *view, &problem)) {
            std::snprintf(error, error_size, "%s: %s", name.c_str(), problem.c_str());
            return -1;
        }
        const RuntimeFilePatch patches[] = {{view->toc_pos, view->toc.size(), view->toc.data()},
                                            {view->header_pos, view->header.size(), view->header.data()}};
        const std::string guest = "/app0/" + name;
        if (runtime_file_overlay(guest.c_str(), view->length, patches, 2)) {
            std::snprintf(error, error_size, "%s: the original view could not be registered", name.c_str());
            return -1;
        }
        OriginalViews()[name] = view;
        std::printf("Headless boot: %s served as before its block patch (%llu bytes)\n", name.c_str(),
                    static_cast<unsigned long long>(view->length));
        ++served;
    }
    return served;
}
