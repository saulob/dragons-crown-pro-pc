// SPDX-License-Identifier: GPL-2.0-or-later
#include "install_benchmark.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <system_error>
#include <vector>

#include "crypto.h"
#include "install_session.h"
#include "utf8.h"

namespace dcp::android {
namespace {

namespace fs = std::filesystem;

double Sec(uint64_t ns) {
    return double(ns) / 1e9;
}

uint64_t Delta(uint64_t later, uint64_t earlier) {
    return later > earlier ? later - earlier : 0;
}

std::string Fixed(double value, int decimals) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
    return buf;
}

double MibPerSec(uint64_t bytes, double seconds) {
    return seconds > 0 ? (double(bytes) / double(1ull << 20)) / seconds : 0.0;
}

std::string HexDigest(const uint8_t (&digest)[32]) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint8_t b : digest) {
        out += kHex[b >> 4];
        out += kHex[b & 15];
    }
    return out;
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

bool IsLinkOrJunction(const fs::path& path) {
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(path, ec))) {
        return true;
    }
#ifdef _WIN32
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return false;
#endif
}

bool RemoveTreeNoFollow(const fs::path& path, std::error_code& ec) {
    ec.clear();
    if (IsLinkOrJunction(path)) {
#ifdef _WIN32
        if (RemoveDirectoryW(path.c_str()) || DeleteFileW(path.c_str())) return true;
        ec = std::error_code(int(GetLastError()), std::system_category());
        return false;
#else
        return fs::remove(path, ec);
#endif
    }
    if (!fs::exists(fs::symlink_status(path, ec))) {
        if (ec == std::errc::no_such_file_or_directory) ec.clear();
        return !ec;
    }
#ifdef _WIN32
    if (fs::is_directory(path, ec)) {
        for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
            if (!RemoveTreeNoFollow(it->path(), ec)) return false;
        }
    }
    if (!ec) fs::remove(path, ec);
#else
    fs::remove_all(path, ec);
#endif
    return !ec;
}

bool HasDotOrParentSegment(const fs::path& path) {
    for (const fs::path& part : path) {
        if (part == "." || part == "..") {
            return true;
        }
    }
    return false;
}

bool PathIsAncestorOrEqual(const fs::path& ancestor, const fs::path& descendant) {
    const fs::path rel = descendant.lexically_relative(ancestor);
    return !rel.empty() && *rel.begin() != "..";
}

class BenchDirGuard {
public:
    BenchDirGuard(const fs::path& base_dir, std::string_view prefix) : base_(base_dir), prefix_(prefix) {
        static std::atomic<uint64_t> seq{0};
        std::error_code ec;
        if (base_.empty() || !base_.is_absolute() || HasProtectedSegment(base_)) {
            error_ = "invalid benchmark base directory";
            return;
        }
        fs::create_directories(base_, ec);
        if (ec) {
            error_ = "cannot create benchmark base directory: " + ec.message();
            return;
        }
        const fs::path canon_base = fs::weakly_canonical(base_, ec).lexically_normal();
        if (ec || canon_base.empty() || !canon_base.is_absolute() || canon_base == canon_base.root_path() ||
            HasProtectedSegment(canon_base) || fs::exists(canon_base / ".git", ec) ||
            fs::exists(canon_base / ".claude", ec)) {
            error_ = "unsafe benchmark base directory";
            return;
        }
        base_ = canon_base;
#ifdef _WIN32
        const long pid = long(_getpid());
#else
        const long pid = long(getpid());
#endif
        const uint64_t id = ++seq;
        const fs::path candidate = base_ / (std::string(prefix_) + std::to_string(pid) + "-" + std::to_string(id));
        if (!fs::create_directory(candidate, ec) || ec) {
            error_ = "cannot create temporary benchmark directory: " + ec.message();
            return;
        }
        if (!IsSafeBenchmarkWorkDir(candidate, base_, prefix_)) {
            error_ = "created benchmark directory failed safety check";
            return;
        }
        dir_ = candidate;
    }

    ~BenchDirGuard() {
        if (!dir_.empty()) {
            RemoveBenchmarkWorkDir(dir_, base_, prefix_);
        }
    }

    BenchDirGuard(const BenchDirGuard&) = delete;
    BenchDirGuard& operator=(const BenchDirGuard&) = delete;

    bool ok() const { return !dir_.empty() && error_.empty(); }
    const fs::path& path() const { return dir_; }
    const std::string& error() const { return error_; }

private:
    fs::path base_;
    std::string prefix_;
    fs::path dir_;
    std::string error_;
};

std::vector<uint8_t> BuildPattern(size_t size) {
    std::vector<uint8_t> buf(size);
    uint64_t state = 0x243f6a8885a308d3ull;
    for (size_t i = 0; i < size; i += 8) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        std::memcpy(buf.data() + i, &state, std::min<size_t>(8, size - i));
    }
    return buf;
}

bool SyncPath(const fs::path& path, uint64_t* elapsed_ns, std::string* error) {
    const uint64_t began = ExtractClockNs();
#ifdef _WIN32
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (elapsed_ns) *elapsed_ns = ExtractClockNs() - began;
        if (error) *error = "CreateFileW sync error " + std::to_string(GetLastError());
        return false;
    }
    const bool ok = FlushFileBuffers(h) != 0;
    if (!ok && error) *error = "FlushFileBuffers error " + std::to_string(GetLastError());
    CloseHandle(h);
    if (elapsed_ns) *elapsed_ns = ExtractClockNs() - began;
    return ok;
#else
    int fd = -1;
    do {
        fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        if (elapsed_ns) *elapsed_ns = ExtractClockNs() - began;
        if (error) *error = std::strerror(errno);
        return false;
    }
    int rc = 0;
    do {
        rc = ::fsync(fd);
    } while (rc != 0 && errno == EINTR);
    const int saved = errno;
    ::close(fd);
    if (elapsed_ns) *elapsed_ns = ExtractClockNs() - began;
    if (rc != 0 && error) *error = std::strerror(saved);
    return rc == 0;
#endif
}

bool ReadFileAndHash(const fs::path& path, size_t chunk_bytes, uint64_t& bytes_read, uint64_t& read_calls,
                     uint64_t& read_ns, uint64_t& hash_ns, std::string& hex_out,
                     const std::function<bool()>& cancelled, std::string& error) {
    bytes_read = 0;
    read_calls = 0;
    read_ns = 0;
    hash_ns = 0;
    hex_out.clear();
    std::vector<uint8_t> buf(chunk_bytes);
    crypto::Sha256Stream hasher;
#ifdef _WIN32
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = "CreateFileW read error " + std::to_string(GetLastError());
        return false;
    }
    for (;;) {
        if (cancelled && cancelled()) {
            CloseHandle(h);
            error = "cancelled";
            return false;
        }
        DWORD got = 0;
        const uint64_t t0 = ExtractClockNs();
        const BOOL ok = ReadFile(h, buf.data(), DWORD(buf.size()), &got, nullptr);
        read_ns += ExtractClockNs() - t0;
        ++read_calls;
        if (!ok) {
            error = "ReadFile error " + std::to_string(GetLastError());
            CloseHandle(h);
            return false;
        }
        if (got == 0) break;
        const uint64_t h0 = ExtractClockNs();
        if (!hasher.Update(buf.data(), size_t(got))) {
            error = "SHA-256 update failed";
            CloseHandle(h);
            return false;
        }
        hash_ns += ExtractClockNs() - h0;
        bytes_read += got;
    }
    CloseHandle(h);
#else
    int fd = -1;
    do {
        fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        error = std::strerror(errno);
        return false;
    }
#ifdef POSIX_FADV_SEQUENTIAL
    posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
    for (;;) {
        if (cancelled && cancelled()) {
            ::close(fd);
            error = "cancelled";
            return false;
        }
        const uint64_t t0 = ExtractClockNs();
        const ssize_t n = ::read(fd, buf.data(), buf.size());
        read_ns += ExtractClockNs() - t0;
        ++read_calls;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            error = std::strerror(errno);
            ::close(fd);
            return false;
        }
        if (n == 0) break;
        const uint64_t h0 = ExtractClockNs();
        if (!hasher.Update(buf.data(), size_t(n))) {
            error = "SHA-256 update failed";
            ::close(fd);
            return false;
        }
        hash_ns += ExtractClockNs() - h0;
        bytes_read += uint64_t(n);
    }
    ::close(fd);
#endif
    uint8_t digest[32];
    const uint64_t h0 = ExtractClockNs();
    const bool finished = hasher.Finish(digest);
    hash_ns += ExtractClockNs() - h0;
    if (!finished) {
        error = "SHA-256 finish failed";
        return false;
    }
    hex_out = HexDigest(digest);
    return true;
}

bool HashDirectoryTree(const fs::path& dir, std::string& hex_out, uint64_t& total_bytes, std::string& error) {
    hex_out.clear();
    total_bytes = 0;
    std::error_code ec;
    std::vector<fs::path> rels;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            rels.push_back(it->path().lexically_relative(dir));
        }
    }
    if (ec) {
        error = "cannot list extracted benchmark files: " + ec.message();
        return false;
    }
    std::sort(rels.begin(), rels.end(), [](const fs::path& a, const fs::path& b) { return Utf8(a) < Utf8(b); });
    crypto::Sha256Stream hasher;
    std::vector<uint8_t> buf(1u << 20);
    for (const fs::path& rel : rels) {
        const std::string name = Utf8(rel);
        const uint64_t name_len = name.size();
        if (!hasher.Update(&name_len, sizeof(name_len)) || !hasher.Update(name.data(), name.size())) {
            error = "hash update failed";
            return false;
        }
        std::ifstream in(dir / rel, std::ios::binary);
        if (!in) {
            error = "cannot read " + name;
            return false;
        }
        uint64_t file_bytes = 0;
        while (in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size())).gcount() > 0) {
            const size_t n = size_t(in.gcount());
            if (!hasher.Update(buf.data(), n)) {
                error = "hash update failed";
                return false;
            }
            file_bytes += n;
        }
        if (!in.eof()) {
            error = "read failed for " + name;
            return false;
        }
        if (!hasher.Update(&file_bytes, sizeof(file_bytes))) {
            error = "hash update failed";
            return false;
        }
        total_bytes += file_bytes;
    }
    uint8_t digest[32];
    if (!hasher.Finish(digest)) {
        error = "hash finish failed";
        return false;
    }
    hex_out = HexDigest(digest);
    return true;
}

std::string FormatStorageCase(const StorageBenchmarkCase& c) {
    std::string line = c.name + ": ";
    if (!c.ok) {
        return line + "FAILED (" + c.error + ")";
    }
    line += Fixed(double(c.bytes) / double(1ull << 20), 1) + " MiB";
    if (c.chunk_bytes) {
        line += " (" + std::to_string(c.chunk_bytes >> 10) + " KiB chunks)";
    }
    line += ", wall " + Fixed(c.wall_seconds, 3) + " s, thread CPU " + Fixed(c.cpu_seconds, 3) + " s";
    if (c.syscalls > 0 || c.syscall_seconds > 0) {
        line += ", syscall " + Fixed(c.syscall_seconds, 3) + " s (" + std::to_string(c.syscalls) + " calls)";
    }
    if (c.hash_seconds > 0) {
        line += ", hash " + Fixed(c.hash_seconds, 3) + " s";
    }
    if (c.flush_seconds > 0) {
        line += ", flush " + Fixed(c.flush_seconds, 3) + " s";
    }
    if (c.sync_seconds > 0) {
        line += ", sync " + Fixed(c.sync_seconds, 3) + " s";
    }
    if (c.cached_mib_s > 0) {
        line += "; cached " + Fixed(c.cached_mib_s, 1) + " MiB/s";
    }
    if (c.durable_mib_s > 0) {
        line += ", durable " + Fixed(c.durable_mib_s, 1) + " MiB/s";
    }
    if (c.verified) {
        line += " [verified]";
    }
    return line;
}

void AccumulateStats(ExtractStats& to, const ExtractStats& from) {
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

} // namespace

bool IsSafeBenchmarkWorkDir(const fs::path& candidate, const fs::path& base_dir, std::string_view prefix) {
    if (candidate.empty() || base_dir.empty() || prefix.empty()) return false;
    if (!candidate.is_absolute() || !base_dir.is_absolute()) return false;
    if (HasDotOrParentSegment(candidate) || HasDotOrParentSegment(base_dir)) return false;
    if (HasProtectedSegment(candidate) || HasProtectedSegment(base_dir)) return false;
    if (IsLinkOrJunction(candidate) || IsLinkOrJunction(base_dir)) return false;

    std::error_code ec;
    const fs::path norm_base = fs::weakly_canonical(base_dir, ec).lexically_normal();
    if (ec || norm_base.empty() || !norm_base.is_absolute() || norm_base == norm_base.root_path() ||
        HasProtectedSegment(norm_base)) {
        return false;
    }
    if (fs::exists(norm_base / ".git", ec) || ec || fs::exists(norm_base / ".claude", ec) || ec) {
        return false;
    }
    const fs::path norm_cand = fs::weakly_canonical(candidate, ec).lexically_normal();
    if (ec || norm_cand.empty() || !norm_cand.is_absolute() || norm_cand == norm_cand.root_path() ||
        HasProtectedSegment(norm_cand)) {
        return false;
    }
    if (norm_cand == norm_base || norm_cand.parent_path() != norm_base) {
        return false;
    }
    const std::string leaf = Utf8(norm_cand.filename());
    if (leaf.size() <= prefix.size() || leaf.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    const fs::path cwd = fs::current_path(ec);
    if (!ec) {
        const fs::path norm_cwd = fs::weakly_canonical(cwd, ec).lexically_normal();
        if (!ec && PathIsAncestorOrEqual(norm_cand, norm_cwd)) {
            return false;
        }
    }
    return true;
}

bool RemoveBenchmarkWorkDir(const fs::path& candidate, const fs::path& base_dir, std::string_view prefix) {
    if (!IsSafeBenchmarkWorkDir(candidate, base_dir, prefix)) {
        return false;
    }
    std::error_code ec;
    return RemoveTreeNoFollow(candidate, ec) && !fs::exists(fs::symlink_status(candidate, ec));
}

StorageBenchmarkResult RunStorageBenchmark(const StorageBenchmarkRequest& request) {
    StorageBenchmarkResult out;
    const auto emit = [&](const std::string& line) {
        out.report += line + "\n";
        if (request.log) request.log(line);
    };
    const auto is_cancelled = [&] { return request.cancelled && request.cancelled(); };

    const uint64_t total_bytes = std::clamp(request.total_bytes, kMinBenchmarkBytes, kMaxBenchmarkBytes);
    BenchDirGuard dir(request.game_dir, kStorageBenchPrefix);
    if (!dir.ok()) {
        emit("storage benchmark failed: " + dir.error());
        return out;
    }

    emit("Installer Storage Benchmark");
    emit("location: " + Utf8(request.game_dir) + " (isolated temporary directory, cleaned automatically)");
    emit("size per case: " + Fixed(double(total_bytes) / double(1ull << 20), 1) + " MiB; extraction code " +
         (ExtractCompiledOptimized() ? "optimized" : "NOT optimized"));

    constexpr size_t kPatternSize = 4u << 20;
    const std::vector<uint8_t> pattern = BuildPattern(kPatternSize);

    // 1. Separate SHA-256 hashing throughput in memory (also builds expected_digest for readback verification).
    std::string expected_digest;
    {
        StorageBenchmarkCase c;
        c.name = "SHA-256 hashing (in memory)";
        c.bytes = total_bytes;
        c.chunk_bytes = kPatternSize;
        const uint64_t w0 = ExtractClockNs(), cpu0 = ThreadCpuNs();
        crypto::Sha256Stream hasher;
        uint64_t remaining = total_bytes;
        bool ok = true;
        while (remaining > 0 && ok) {
            if (is_cancelled()) {
                out.cancelled = true;
                emit("storage benchmark cancelled");
                return out;
            }
            const size_t take = size_t(std::min<uint64_t>(remaining, pattern.size()));
            ok = hasher.Update(pattern.data(), take);
            remaining -= take;
        }
        uint8_t digest[32];
        ok = ok && hasher.Finish(digest);
        const uint64_t w1 = ExtractClockNs(), cpu1 = ThreadCpuNs();
        c.wall_seconds = Sec(Delta(w1, w0));
        c.hash_seconds = c.wall_seconds;
        c.cpu_seconds = Sec(Delta(cpu1, cpu0));
        c.cached_mib_s = MibPerSec(total_bytes, c.wall_seconds);
        c.ok = ok;
        c.verified = ok;
        if (ok) expected_digest = HexDigest(digest);
        else c.error = "SHA-256 failed";
        out.cases.push_back(c);
        emit("  " + FormatStorageCase(c));
    }

    const fs::path bench_file = dir.path() / "storage-bench.bin";

    // Helper for direct OS writes (POSIX write without O_DIRECT / Win32 WriteFile) via InstallFileWriter.
    const auto run_direct = [&](const std::string& name, size_t chunk_bytes, bool keep_file) -> bool {
        if (is_cancelled()) {
            out.cancelled = true;
            return false;
        }
        StorageBenchmarkCase c;
        c.name = name;
        c.bytes = total_bytes;
        c.chunk_bytes = chunk_bytes;
        const uint64_t w0 = ExtractClockNs(), cpu0 = ThreadCpuNs();
        InstallFileWriter writer;
        std::string err;
        bool ok = writer.Open(bench_file, &err);
        uint64_t remaining = total_bytes;
        WriteChunkStats ws;
        while (ok && remaining > 0) {
            if (is_cancelled()) {
                writer.Close();
                out.cancelled = true;
                return false;
            }
            const size_t take = size_t(std::min<uint64_t>(remaining, chunk_bytes));
            ok = writer.Write(pattern.data(), take, &ws, &err);
            remaining -= take;
        }
        uint64_t flush_ns = 0, sync_ns = 0, close_ns = 0;
        const uint64_t after_write = ExtractClockNs();
        if (ok) ok = writer.Flush(&flush_ns, &err);
        if (ok) ok = writer.Sync(&sync_ns, &err);
        const bool closed = writer.Close(&close_ns, &err);
        ok = ok && closed;
        const uint64_t w1 = ExtractClockNs(), cpu1 = ThreadCpuNs();
        c.syscalls = ws.syscalls;
        c.syscall_seconds = Sec(ws.syscall_ns);
        c.flush_seconds = Sec(flush_ns);
        c.sync_seconds = Sec(sync_ns + close_ns);
        c.wall_seconds = Sec(Delta(w1, w0));
        c.cpu_seconds = Sec(Delta(cpu1, cpu0));
        c.cached_mib_s = MibPerSec(total_bytes, Sec(Delta(after_write, w0)));
        c.durable_mib_s = MibPerSec(total_bytes, c.wall_seconds);
        c.ok = ok;
        if (!ok) c.error = err;
        out.cases.push_back(c);
        emit("  " + FormatStorageCase(c));
        if (!keep_file) {
            std::error_code ec;
            fs::remove(bench_file, ec);
        }
        return ok;
    };

    // 2. Direct POSIX write (without O_DIRECT) / Win32 WriteFile at practical chunk sizes.
    for (const size_t chunk : {size_t(64) << 10, size_t(256) << 10, size_t(1) << 20, size_t(4) << 20}) {
        run_direct("Direct OS write (no O_DIRECT)", chunk, false);
        if (out.cancelled) {
            emit("storage benchmark cancelled");
            return out;
        }
    }

    // 3. Existing installer writer (InstallFileWriter, 4 MiB chunks) — kept for readback verification below.
    run_direct("Installer writer (InstallFileWriter)", kPatternSize, true);
    if (out.cancelled) {
        emit("storage benchmark cancelled");
        return out;
    }

    // 4. Sequential readback & SHA-256 verification of the file written by InstallFileWriter.
    {
        StorageBenchmarkCase c;
        c.name = "Sequential readback + verify";
        c.chunk_bytes = kPatternSize;
        const uint64_t w0 = ExtractClockNs(), cpu0 = ThreadCpuNs();
        uint64_t bytes_read = 0, read_calls = 0, read_ns = 0, hash_ns = 0;
        std::string digest, err;
        const bool read_ok = ReadFileAndHash(bench_file, kPatternSize, bytes_read, read_calls, read_ns, hash_ns, digest,
                                             request.cancelled, err);
        const uint64_t w1 = ExtractClockNs(), cpu1 = ThreadCpuNs();
        if (is_cancelled() || err == "cancelled") {
            out.cancelled = true;
            emit("storage benchmark cancelled");
            return out;
        }
        c.bytes = bytes_read;
        c.syscalls = read_calls;
        c.syscall_seconds = Sec(read_ns);
        c.hash_seconds = Sec(hash_ns);
        c.wall_seconds = Sec(Delta(w1, w0));
        c.cpu_seconds = Sec(Delta(cpu1, cpu0));
        c.cached_mib_s = MibPerSec(bytes_read, c.wall_seconds);
        c.verified = read_ok && bytes_read == total_bytes && digest == expected_digest;
        c.ok = c.verified;
        if (!c.ok) {
            c.error = !read_ok ? err : "readback mismatch (" + std::to_string(bytes_read) + " bytes, sha256 " + digest + ")";
        }
        out.cases.push_back(c);
        emit("  " + FormatStorageCase(c));
        std::error_code ec;
        fs::remove(bench_file, ec);
    }

    // 5. Sequential buffered FILE* (fwrite with 1 MiB setvbuf buffer).
    {
        if (is_cancelled()) {
            out.cancelled = true;
            emit("storage benchmark cancelled");
            return out;
        }
        StorageBenchmarkCase c;
        c.name = "Sequential buffered FILE* (1 MiB setvbuf)";
        c.bytes = total_bytes;
        c.chunk_bytes = kPatternSize;
        std::vector<char> stdio_buf(1u << 20);
        const uint64_t w0 = ExtractClockNs(), cpu0 = ThreadCpuNs();
#ifdef _WIN32
        FILE* fp = _wfopen(bench_file.c_str(), L"wb");
#else
        FILE* fp = std::fopen(bench_file.c_str(), "wb");
#endif
        bool ok = fp != nullptr;
        std::string err;
        if (!ok) {
            err = "fopen failed";
        } else {
            std::setvbuf(fp, stdio_buf.data(), _IOFBF, stdio_buf.size());
        }
        uint64_t write_ns = 0, calls = 0, remaining = total_bytes;
        while (ok && remaining > 0) {
            if (is_cancelled()) {
                std::fclose(fp);
                out.cancelled = true;
                emit("storage benchmark cancelled");
                return out;
            }
            const size_t take = size_t(std::min<uint64_t>(remaining, pattern.size()));
            const uint64_t t0 = ExtractClockNs();
            const size_t wrote = std::fwrite(pattern.data(), 1, take, fp);
            write_ns += ExtractClockNs() - t0;
            ++calls;
            if (wrote != take) {
                ok = false;
                err = "fwrite short write";
            }
            remaining -= take;
        }
        const uint64_t f0 = ExtractClockNs();
        if (ok && std::fflush(fp) != 0) {
            ok = false;
            err = "fflush failed";
        }
        const uint64_t f1 = ExtractClockNs();
        uint64_t sync_ns = 0;
        if (ok) {
            const uint64_t s0 = ExtractClockNs();
#ifdef _WIN32
            if (_commit(_fileno(fp)) != 0) {
                ok = false;
                err = "_commit failed";
            }
#else
            int rc = 0;
            do {
                rc = ::fsync(fileno(fp));
            } while (rc != 0 && errno == EINTR);
            if (rc != 0) {
                ok = false;
                err = std::strerror(errno);
            }
#endif
            sync_ns = ExtractClockNs() - s0;
        }
        if (fp && std::fclose(fp) != 0 && ok) {
            ok = false;
            err = "fclose failed";
        }
        const uint64_t w1 = ExtractClockNs(), cpu1 = ThreadCpuNs();
        c.syscalls = calls;
        c.syscall_seconds = Sec(write_ns);
        c.flush_seconds = Sec(Delta(f1, f0));
        c.sync_seconds = Sec(sync_ns);
        c.wall_seconds = Sec(Delta(w1, w0));
        c.cpu_seconds = Sec(Delta(cpu1, cpu0));
        c.cached_mib_s = MibPerSec(total_bytes, Sec(Delta(f1, w0)));
        c.durable_mib_s = MibPerSec(total_bytes, c.wall_seconds);
        c.ok = ok;
        c.error = err;
        out.cases.push_back(c);
        emit("  " + FormatStorageCase(c));
        std::error_code ec;
        fs::remove(bench_file, ec);
    }

    // 6. Sequential std::ofstream (default buffer, without pubsetbuf(nullptr, 0)).
    {
        if (is_cancelled()) {
            out.cancelled = true;
            emit("storage benchmark cancelled");
            return out;
        }
        StorageBenchmarkCase c;
        c.name = "Sequential std::ofstream (default buffer)";
        c.bytes = total_bytes;
        c.chunk_bytes = kPatternSize;
        const uint64_t w0 = ExtractClockNs(), cpu0 = ThreadCpuNs();
        std::ofstream stream(bench_file, std::ios::binary | std::ios::trunc);
        bool ok = bool(stream);
        std::string err = ok ? "" : "ofstream open failed";
        uint64_t write_ns = 0, calls = 0, remaining = total_bytes;
        while (ok && remaining > 0) {
            if (is_cancelled()) {
                stream.close();
                out.cancelled = true;
                emit("storage benchmark cancelled");
                return out;
            }
            const size_t take = size_t(std::min<uint64_t>(remaining, pattern.size()));
            const uint64_t t0 = ExtractClockNs();
            ok = bool(stream.write(reinterpret_cast<const char*>(pattern.data()), std::streamsize(take)));
            write_ns += ExtractClockNs() - t0;
            ++calls;
            if (!ok) err = "ofstream write failed";
            remaining -= take;
        }
        const uint64_t f0 = ExtractClockNs();
        if (ok && !stream.flush()) {
            ok = false;
            err = "ofstream flush failed";
        }
        stream.close();
        const uint64_t f1 = ExtractClockNs();
        uint64_t sync_ns = 0;
        if (ok) ok = SyncPath(bench_file, &sync_ns, &err);
        const uint64_t w1 = ExtractClockNs(), cpu1 = ThreadCpuNs();
        c.syscalls = calls;
        c.syscall_seconds = Sec(write_ns);
        c.flush_seconds = Sec(Delta(f1, f0));
        c.sync_seconds = Sec(sync_ns);
        c.wall_seconds = Sec(Delta(w1, w0));
        c.cpu_seconds = Sec(Delta(cpu1, cpu0));
        c.cached_mib_s = MibPerSec(total_bytes, Sec(Delta(f1, w0)));
        c.durable_mib_s = MibPerSec(total_bytes, c.wall_seconds);
        c.ok = ok;
        c.error = err;
        out.cases.push_back(c);
        emit("  " + FormatStorageCase(c));
        std::error_code ec;
        fs::remove(bench_file, ec);
    }

    // 7. Bounded reproducer of the previous pubsetbuf(nullptr, 0) bug (capped at 1 MiB / 5 s).
    if (request.legacy_probe_bytes > 0 && !is_cancelled()) {
        const uint64_t probe_bytes = std::min<uint64_t>(request.legacy_probe_bytes, 2ull << 20);
        constexpr size_t kSlice = 64u << 10;
        StorageBenchmarkCase c;
        c.name = "Legacy bug reproducer (ofstream pubsetbuf(0,0))";
        c.chunk_bytes = kSlice;
        const uint64_t w0 = ExtractClockNs(), cpu0 = ThreadCpuNs();
        std::ofstream stream;
        stream.rdbuf()->pubsetbuf(nullptr, 0);
        stream.open(bench_file, std::ios::binary | std::ios::trunc);
        bool ok = bool(stream);
        std::string err = ok ? "" : "ofstream open failed";
        uint64_t done = 0, write_ns = 0, calls = 0;
        while (ok && done < probe_bytes) {
            if (is_cancelled()) {
                stream.close();
                out.cancelled = true;
                emit("storage benchmark cancelled");
                return out;
            }
            if (Sec(Delta(ExtractClockNs(), w0)) >= 5.0 && done > 0) {
                break;
            }
            const size_t take = size_t(std::min<uint64_t>(probe_bytes - done, kSlice));
            const uint64_t t0 = ExtractClockNs();
            ok = bool(stream.write(reinterpret_cast<const char*>(pattern.data()), std::streamsize(take)));
            write_ns += ExtractClockNs() - t0;
            ++calls;
            if (!ok) err = "legacy ofstream write failed";
            done += take;
        }
        const uint64_t f0 = ExtractClockNs();
        if (ok) stream.flush();
        stream.close();
        const uint64_t w1 = ExtractClockNs(), cpu1 = ThreadCpuNs();
        c.bytes = done;
        c.syscalls = calls;
        c.syscall_seconds = Sec(write_ns);
        c.flush_seconds = Sec(Delta(w1, f0));
        c.wall_seconds = Sec(Delta(w1, w0));
        c.cpu_seconds = Sec(Delta(cpu1, cpu0));
        c.cached_mib_s = MibPerSec(done, c.wall_seconds);
        c.ok = ok && done > 0;
        c.error = err;
        out.cases.push_back(c);
        emit("  " + FormatStorageCase(c));
        std::error_code ec;
        fs::remove(bench_file, ec);
    }

    out.ok = std::all_of(out.cases.begin(), out.cases.end(), [](const StorageBenchmarkCase& c) { return c.ok; });
    emit(std::string("storage benchmark result: ") + (out.ok ? "PASS" : "FAILED"));
    return out;
}

PkgBenchmarkResult RunPkgExtractionBenchmark(const PkgBenchmarkRequest& request) {
    PkgBenchmarkResult out;
    const auto emit = [&](const std::string& line) {
        out.report += line + "\n";
        if (request.log) request.log(line);
    };
    const auto is_cancelled = [&] { return request.cancelled && request.cancelled(); };

    const uint64_t max_bytes = std::clamp(request.max_bytes, kMinBenchmarkBytes, kMaxBenchmarkBytes);
    BenchDirGuard dir(request.game_dir, kPkgBenchPrefix);
    if (!dir.ok()) {
        emit("PKG extraction benchmark failed: " + dir.error());
        return out;
    }

    Package package;
#ifndef _WIN32
    const PackageResult opened = request.fd >= 0 ? package.OpenDescriptor(request.fd, request.name)
                                                 : package.Open(request.source);
#else
    const PackageResult opened = package.Open(request.source);
#endif
    if (!opened.ok()) {
        emit("PKG extraction benchmark failed: cannot open package (" + opened.detail + ")");
        return out;
    }
    out.content_id = package.content_id();
    out.source_summary = SourceSummary(DescribeSfo(package.sfo()));
    const PackageResult loaded = package.LoadFiles();
    if (!loaded.ok()) {
        emit("PKG extraction benchmark failed: cannot load package files (" + loaded.detail + ")");
        return out;
    }

    const uint64_t target_bytes = std::min(max_bytes, package.total_bytes());
    emit("PKG Extraction Benchmark");
    emit("source: " + request.name + " (" + out.content_id + "; " + out.source_summary + ")");
    emit("bounded slice: " + Fixed(double(target_bytes) / double(1ull << 20), 1) + " MiB of " +
         Fixed(double(package.total_bytes()) / double(1ull << 20), 1) + " MiB; extraction code " +
         (ExtractCompiledOptimized() ? "optimized" : "NOT optimized") + "; installed game untouched");

    struct ModeSpec {
        const char* tag;
        const char* label;
        bool pipelined;
        ExtractWriterMode writer;
    };
    constexpr ModeSpec kModes[] = {
        {"a", "A. Previous sequential (std::ofstream default)", false, ExtractWriterMode::kBufferedStream},
        {"b", "B. Optimized sequential (direct OS writer)", false, ExtractWriterMode::kDirect},
        {"c", "C. Three-thread pipeline (std::ofstream default)", true, ExtractWriterMode::kBufferedStream},
        {"d", "D. Three-thread pipeline (direct OS writer)", true, ExtractWriterMode::kDirect},
    };

    for (const ModeSpec& spec : kModes) {
        if (is_cancelled()) {
            out.cancelled = true;
            emit("PKG extraction benchmark cancelled");
            return out;
        }
        const fs::path mode_dir = dir.path() / spec.tag;
        PkgBenchmarkModeResult m;
        m.label = spec.label;
        m.pipelined = spec.pipelined;
        m.writer_mode = spec.writer;

        ExtractMonitor monitor;
        ExtractOptions options;
        options.pipelined = spec.pipelined;
        options.writer_mode = spec.writer;
        options.max_bytes = target_bytes;
        options.skip_metadata = true;
        options.interval_seconds = 0;
        options.monitor = &monitor;
        options.file_done = [&](const ExtractStats& file) { AccumulateStats(m.stats, file); };

        const uint64_t wall0 = ExtractClockNs();
        const uint64_t caller_cpu0 = ThreadCpuNs();
        const PackageResult extracted = package.Extract(
            mode_dir, [&](uint64_t, uint64_t) { return !is_cancelled(); },
            [&](const std::string& rel) { m.files.push_back(rel); }, options);
        const uint64_t wall1 = ExtractClockNs();
        const uint64_t caller_cpu1 = ThreadCpuNs();

        m.wall_seconds = Sec(Delta(wall1, wall0));
        if (spec.pipelined) {
            m.read_cpu_seconds = Sec(monitor.SampleStageCpuNs(0));
            m.decode_cpu_seconds = Sec(monitor.SampleStageCpuNs(1));
            m.write_cpu_seconds = Sec(Delta(caller_cpu1, caller_cpu0));
            m.cpu_seconds = m.read_cpu_seconds + m.decode_cpu_seconds + m.write_cpu_seconds;
        } else {
            m.write_cpu_seconds = Sec(Delta(caller_cpu1, caller_cpu0));
            m.cpu_seconds = m.write_cpu_seconds;
        }

        if (extracted.code == PackageResult::kCancelled) {
            out.cancelled = true;
            std::error_code ec;
            RemoveTreeNoFollow(mode_dir, ec);
            emit("PKG extraction benchmark cancelled");
            return out;
        }
        if (!extracted.ok()) {
            m.ok = false;
            m.error = extracted.detail;
        } else {
            std::string hash_err;
            uint64_t hashed_bytes = 0;
            if (!HashDirectoryTree(mode_dir, m.output_sha256, hashed_bytes, hash_err)) {
                m.ok = false;
                m.error = hash_err;
            } else {
                m.ok = hashed_bytes == target_bytes;
                m.bytes = hashed_bytes;
                m.mib_s = MibPerSec(hashed_bytes, m.wall_seconds);
                if (!m.ok) {
                    m.error = "expected " + std::to_string(target_bytes) + " bytes, got " + std::to_string(hashed_bytes);
                }
            }
        }
        std::error_code ec;
        RemoveTreeNoFollow(mode_dir, ec);

        std::string file_list;
        for (size_t i = 0; i < m.files.size(); ++i) {
            if (i) file_list += ", ";
            file_list += m.files[i];
        }
        if (!m.ok) {
            emit("  " + m.label + ": FAILED (" + m.error + ")");
        } else {
            emit("  " + m.label + ": " + Fixed(double(m.bytes) / double(1ull << 20), 1) + " MiB in " +
                 Fixed(m.wall_seconds, 3) + " s (" + Fixed(m.mib_s, 1) + " MiB/s), CPU " + Fixed(m.cpu_seconds, 3) +
                 " s (read " + Fixed(m.read_cpu_seconds, 3) + " s, decode " + Fixed(m.decode_cpu_seconds, 3) +
                 " s, write " + Fixed(m.write_cpu_seconds, 3) + " s); files: [" + file_list + "]");
            emit("    stages: read " + Fixed(m.stats.read_seconds, 3) + " s (" + std::to_string(m.stats.read_calls) +
                 " calls), decrypt " + Fixed(m.stats.decrypt_seconds, 3) + " s, inflate " +
                 Fixed(m.stats.inflate_seconds, 3) + " s, write " + Fixed(m.stats.write_seconds, 3) + " s (syscall " +
                 Fixed(m.stats.write_syscall_seconds, 3) + " s / " + std::to_string(m.stats.write_syscalls) +
                 " syscalls, userspace " + Fixed(m.stats.write_userspace_seconds, 3) + " s, hash " +
                 Fixed(m.stats.write_hash_seconds, 3) + " s, memcpy " + Fixed(m.stats.write_memcpy_seconds, 3) +
                 " s, flush/sync " + Fixed(m.stats.write_flush_sync_seconds, 3) + " s, progress " +
                 Fixed(m.stats.write_progress_seconds, 3) + " s, queue wait " +
                 Fixed(m.stats.write_queue_wait_seconds, 3) + " s); sha256 " + m.output_sha256.substr(0, 16) + "...");
        }
        out.modes.push_back(std::move(m));
    }

    const bool all_ok = !out.modes.empty() &&
                        std::all_of(out.modes.begin(), out.modes.end(), [](const PkgBenchmarkModeResult& m) { return m.ok; });
    out.outputs_identical = all_ok;
    if (all_ok) {
        const std::string& ref_hash = out.modes[0].output_sha256;
        const uint64_t ref_bytes = out.modes[0].bytes;
        for (const PkgBenchmarkModeResult& m : out.modes) {
            if (m.output_sha256 != ref_hash || m.bytes != ref_bytes) {
                out.outputs_identical = false;
            }
        }
    }
    out.ok = all_ok && out.outputs_identical;
    emit(std::string("byte-identical across all 4 modes: ") + (out.outputs_identical ? "YES" : "NO"));
    if (out.ok) {
        const auto best = std::max_element(out.modes.begin(), out.modes.end(),
                                           [](const PkgBenchmarkModeResult& a, const PkgBenchmarkModeResult& b) {
                                               return a.mib_s < b.mib_s;
                                           });
        emit("fastest mode: " + best->label + " (" + Fixed(best->mib_s, 1) + " MiB/s)");
    }
    emit(std::string("PKG extraction benchmark result: ") + (out.ok ? "PASS" : "FAILED"));
    return out;
}

} // namespace dcp::android
