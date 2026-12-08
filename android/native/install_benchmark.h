// SPDX-License-Identifier: GPL-2.0-or-later
// Bounded, cancellable storage and PKG extraction benchmarks on the installer's own storage location.
// Plain C++, so desktop Windows and Linux tests compile and validate it directly.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "pkg_extract.h"

namespace dcp::android {

inline constexpr std::string_view kStorageBenchPrefix = ".dcp-storage-bench-";
inline constexpr std::string_view kPkgBenchPrefix = ".dcp-pkg-bench-";
inline constexpr uint64_t kDefaultBenchmarkBytes = 32ull << 20;
inline constexpr uint64_t kMinBenchmarkBytes = 1ull << 20;
inline constexpr uint64_t kMaxBenchmarkBytes = 64ull << 20;

// Verifies `candidate` is a non-symlink direct child of `base_dir` whose name begins with `prefix`,
// outside any protected (.git/.claude) or root path.
bool IsSafeBenchmarkWorkDir(const std::filesystem::path& candidate, const std::filesystem::path& base_dir,
                            std::string_view prefix);
bool RemoveBenchmarkWorkDir(const std::filesystem::path& candidate, const std::filesystem::path& base_dir,
                            std::string_view prefix);

struct StorageBenchmarkRequest {
    std::filesystem::path game_dir;
    uint64_t total_bytes = kDefaultBenchmarkBytes;
    uint64_t legacy_probe_bytes = 1ull << 20; // 0 skips the legacy unbuffered-stream reproducer
    std::function<bool()> cancelled;
    std::function<void(const std::string&)> log;
};

struct StorageBenchmarkCase {
    std::string name;
    uint64_t bytes = 0;
    uint64_t chunk_bytes = 0;
    uint64_t syscalls = 0;
    double wall_seconds = 0;
    double cpu_seconds = 0;
    double syscall_seconds = 0;
    double hash_seconds = 0;
    double flush_seconds = 0;
    double sync_seconds = 0;
    double cached_mib_s = 0;
    double durable_mib_s = 0;
    bool verified = false;
    bool ok = false;
    std::string error;
};

struct StorageBenchmarkResult {
    bool ok = false;
    bool cancelled = false;
    std::vector<StorageBenchmarkCase> cases;
    std::string report;
};

StorageBenchmarkResult RunStorageBenchmark(const StorageBenchmarkRequest& request);

struct PkgBenchmarkRequest {
    int fd = -1; // POSIX descriptor (Android SAF document), read with pread
    std::filesystem::path source;
    std::string name;
    std::filesystem::path game_dir;
    uint64_t max_bytes = kDefaultBenchmarkBytes;
    std::function<bool()> cancelled;
    std::function<void(const std::string&)> log;
};

struct PkgBenchmarkModeResult {
    std::string label;
    bool pipelined = false;
    ExtractWriterMode writer_mode = ExtractWriterMode::kDirect;
    bool ok = false;
    std::string error;
    uint64_t bytes = 0;
    double wall_seconds = 0;
    double cpu_seconds = 0;
    double read_cpu_seconds = 0;
    double decode_cpu_seconds = 0;
    double write_cpu_seconds = 0;
    double mib_s = 0;
    std::vector<std::string> files;
    std::string output_sha256;
    ExtractStats stats;
};

struct PkgBenchmarkResult {
    bool ok = false;
    bool cancelled = false;
    bool outputs_identical = false;
    std::string content_id;
    std::string source_summary;
    std::vector<PkgBenchmarkModeResult> modes;
    std::string report;
};

PkgBenchmarkResult RunPkgExtractionBenchmark(const PkgBenchmarkRequest& request);

} // namespace dcp::android
