// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// Unpacks a PS4 fake package (fPKG) into a game folder: shadPS4's PKG extractor (src/core/file_format/pkg.cpp,
// pfs.h, pkg_type.cpp and src/core/crypto, removed upstream in "code: Remove fpkg code"), with crypto.h (CNG or OpenSSL) in place of
// Crypto++. scripts/pkg_extract.py follows the same code and writes the same files.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dcp {

struct PackageResult {
    enum Code { kOk, kNotPackage, kUnsupported, kIncomplete, kReadFailed, kWriteFailed, kCancelled };
    Code code = kOk;
    std::string detail; // for the log, not the UI
    bool ok() const { return code == kOk; }
};

struct PackageFile {
    std::string path;
    uint64_t size = 0;
};

// The unpacking pipeline reads, decrypts and writes in units of this many bytes.
constexpr uint64_t kExtractChunkBytes = 4ull << 20;

struct WriteChunkStats {
    uint64_t syscalls = 0;
    uint64_t syscall_ns = 0;
};

// Calls `write_fn(ptr, remaining, err)` until `size` bytes are written or a non-retryable error occurs.
bool WriteAllWith(const uint8_t* data, size_t size,
                  const std::function<int64_t(const uint8_t*, size_t, int&)>& write_fn,
                  WriteChunkStats* stats = nullptr, int* out_err = nullptr, bool retry_eintr = true);

// Direct OS sequential file writer (POSIX open/write on Linux/Android, Win32 CreateFileW/WriteFile on Windows).
class InstallFileWriter {
public:
    InstallFileWriter();
    ~InstallFileWriter();
    InstallFileWriter(const InstallFileWriter&) = delete;
    InstallFileWriter& operator=(const InstallFileWriter&) = delete;

    bool Open(const std::filesystem::path& path, std::string* error = nullptr);
    bool Write(const uint8_t* data, size_t size, WriteChunkStats* stats = nullptr, std::string* error = nullptr);
    bool Flush(uint64_t* elapsed_ns = nullptr, std::string* error = nullptr);
    bool Sync(uint64_t* elapsed_ns = nullptr, std::string* error = nullptr);
    bool Close(uint64_t* elapsed_ns = nullptr, std::string* error = nullptr);
    bool IsOpen() const;

private:
    struct Handle;
    std::unique_ptr<Handle> handle_;
};

enum class ExtractWriterMode {
    kDirect,
    kBufferedStream,
};

// What unpacking one file (or, with an empty path, everything so far) cost. Stage times are summed over the chunks,
// so with the pipeline running they add up to more than `seconds`.
struct ExtractStats {
    std::string path;
    uint64_t packed_bytes = 0;   // read from the package, aligned to its sectors
    uint64_t unpacked_bytes = 0; // written
    uint64_t read_calls = 0, write_calls = 0, write_syscalls = 0;
    uint64_t stored_blocks = 0, deflated_blocks = 0;
    double seconds = 0, read_seconds = 0, decrypt_seconds = 0, inflate_seconds = 0, write_seconds = 0;
    double write_syscall_seconds = 0, write_userspace_seconds = 0, write_hash_seconds = 0;
    double write_memcpy_seconds = 0, write_flush_sync_seconds = 0, write_queue_wait_seconds = 0;
    double write_progress_seconds = 0;
};

// The live state of a running extraction. Stage threads update activity atomically and register their OS thread
// handles so the heartbeat thread can sample live per-thread CPU clocks at the heartbeat timestamp.
struct ExtractMonitor {
    enum Activity : int { kIdle, kWaitingForBuffer, kWaitingForData, kReading, kDecrypting, kInflating, kWriting, kDone };
    struct Stage {
        std::atomic<int> activity{kIdle};
        std::atomic<uint64_t> since_ns{0};       // ExtractClockNs() when the activity began
        std::atomic<uint64_t> cpu_ns{0};         // stage thread CPU time at the last transition
        std::atomic<uint64_t> cpu_sampled_ns{0}; // ExtractClockNs() when cpu_ns was taken
        std::atomic<uint64_t> chunks{0};         // finished
    };
    ExtractMonitor();
    ~ExtractMonitor();
    ExtractMonitor(const ExtractMonitor&) = delete;
    ExtractMonitor& operator=(const ExtractMonitor&) = delete;

    // Live CPU time of stage 0 (read), 1 (decode) or 2 (write) at this instant, or its final CPU time after exit.
    uint64_t SampleStageCpuNs(int stage_index, uint64_t* sampled_at_ns = nullptr) const;

    Stage read, decode, write;
    std::atomic<int> raw_queued{0}, ready_queued{0}; // chunks waiting for the decode and write stages
    std::atomic<uint64_t> written{0};
    std::atomic<bool> running{false}, pipelined{false};

    struct Live;
    std::unique_ptr<Live> live;
};

const char* ExtractActivityName(int activity);
uint64_t ExtractClockNs();
// The calling thread's and the process's CPU time in nanoseconds, 0 where the system does not report it.
uint64_t ThreadCpuNs();
uint64_t ProcessCpuNs();
// A clock that also counts the time the device slept (Linux and Android CLOCK_BOOTTIME), 0 elsewhere: compared with
// ExtractClockNs it shows how long the device was suspended.
uint64_t BootClockNs();
// Whether pkg_extract.cpp (AES-XTS, inflate and the pipeline) was compiled with optimization.
bool ExtractCompiledOptimized();

struct ExtractOptions {
    std::function<void(const ExtractStats&)> file_done;
    // Called about every `interval_seconds` with the totals so far; `seconds` is the time since the start.
    std::function<void(const ExtractStats& totals)> interval;
    double interval_seconds = 10;
    // Read, decrypt and write in three threads (the default); false runs the same stages one after the other.
    bool pipelined = true;
    ExtractWriterMode writer_mode = ExtractWriterMode::kDirect;
    // Non-zero stops cleanly after extracting at most this many file payload bytes (for bounded benchmarks).
    uint64_t max_bytes = 0;
    bool skip_metadata = false;
    ExtractMonitor* monitor = nullptr;
};

// The extraction's fixed design, for the logs: buffers in flight and threads.
constexpr int kExtractSlotsInFlight = 3;
constexpr int kExtractThreads = 3;

class Package {
public:
    Package();
    ~Package();
    Package(const Package&) = delete;
    Package& operator=(const Package&) = delete;

    // The header, the entry table and param.sfo.
    PackageResult Open(const std::filesystem::path& path);
#ifndef _WIN32
    // The same from an open regular file (a copy of `fd` is kept), for sources that have no readable path, such as an
    // Android document. `name` is only for messages.
    PackageResult OpenDescriptor(int fd, const std::string& name);
#endif
    // The keys and the inner file system's file list. Packages encrypted for a console are kUnsupported.
    PackageResult LoadFiles();
    // The metadata entries into sce_sys, then every file of the package, into `out`. `progress` returns false to
    // cancel; `file`, when set, receives each file's package path before it is written.
    PackageResult Extract(const std::filesystem::path& out,
                          const std::function<bool(uint64_t done, uint64_t total)>& progress,
                          const std::function<void(const std::string& path)>& file = {},
                          const ExtractOptions& options = {});

    // The files of the inner file system, after LoadFiles.
    std::vector<PackageFile> Files() const;
    // One file's bytes, read without writing anything; kIncomplete when it is absent or larger than `max_bytes`.
    PackageResult ReadFile(const std::string& path, uint64_t max_bytes, std::vector<uint8_t>& out);

    // `length` bytes of one file from `offset`, read without writing anything.
    PackageResult ReadFileRange(const std::string& path, uint64_t offset, size_t length, std::vector<uint8_t>& out);

    const std::string& content_id() const;
    const std::string& sfo() const;
    uint64_t total_bytes() const;
    size_t file_count() const;

private:
    PackageResult ReadHeader(const std::string& name);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dcp
