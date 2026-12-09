// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from shadPS4 d339b3f7 (the parent of be22674f, which removed it); see pkg_extract.h.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "pkg_extract.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

#include "crypto.h"
#include "pkg_keys.h"
#include "pkg_xts.h"
#include "utf8.h"

namespace dcp {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

constexpr uint32_t kPkgMagic = 0x7F434E54;
constexpr uint32_t kPfscMagic = 0x43534650; // "PFSC"
constexpr uint32_t kEntryKeys = 0x10, kImageKey = 0x20, kParamSfo = 0x1000;
// Lower ids are the package's own digests and keys, not game files.
constexpr uint32_t kFirstMetadataEntry = 0x400;
constexpr uint32_t kEntryEncrypted = 0x80000000;
constexpr uint32_t kFakeImageKeyIndex = 3;
constexpr size_t kMaxEntries = 4096;
constexpr uint64_t kBlockSize = 0x10000;
constexpr size_t kInodeSize = 0xA8;
constexpr uint64_t kChunkBlocks = kExtractChunkBytes / kBlockSize;
constexpr int32_t kPfsFile = 2, kPfsDir = 3;

using namespace pkg_keys;

struct RsaKeyset {
    const uint8_t* modulus;
    const uint8_t* prime1;
    const uint8_t* prime2;
};
constexpr RsaKeyset kFakeKeyset{kFakeKeysetModulus, kFakeKeysetPrime1, kFakeKeysetPrime2};
constexpr RsaKeyset kPkgDerivedKey3Keyset{kPkgDerivedKey3KeysetModulus, kPkgDerivedKey3KeysetPrime1,
                                          kPkgDerivedKey3KeysetPrime2};

// pkg_type.cpp's names for the metadata entries a game package carries; others are written under their number.
constexpr struct {
    uint32_t id;
    const char* name;
} kEntryNames[] = {
    {0x0400, "license.dat"},
    {0x0401, "license.info"},
    {0x0402, "nptitle.dat"},
    {0x0403, "npbind.dat"},
    {0x0404, "selfinfo.dat"},
    {0x0406, "imageinfo.dat"},
    {0x0407, "target-deltainfo.dat"},
    {0x0408, "origin-deltainfo.dat"},
    {0x0409, "psreserved.dat"},
    {0x1000, "param.sfo"},
    {0x1001, "playgo-chunk.dat"},
    {0x1002, "playgo-chunk.sha"},
    {0x1003, "playgo-manifest.xml"},
    {0x1004, "pronunciation.xml"},
    {0x1005, "pronunciation.sig"},
    {0x1006, "pic1.png"},
    {0x1007, "pubtoolinfo.dat"},
    {0x1008, "app/playgo-chunk.dat"},
    {0x1009, "app/playgo-chunk.sha"},
    {0x100A, "app/playgo-manifest.xml"},
    {0x100B, "shareparam.json"},
    {0x100C, "shareoverlayimage.png"},
    {0x100D, "save_data.png"},
    {0x100E, "shareprivacyguardimage.png"},
    {0x1200, "icon0.png"},
    {0x1220, "pic0.png"},
    {0x1240, "snd0.at9"},
    {0x1280, "icon0.dds"},
    {0x12A0, "pic0.dds"},
    {0x12C0, "pic1.dds"},
    {0x1400, "trophy/trophy00.trp"},
};

// pfs.h
constexpr uint16_t kPfsSigned = 0x1, kPfsIs64Bit = 0x2;
constexpr uint32_t kInodeCompressed = 0x1;

struct PfsHeader {
    int64_t version, magic, id;
    uint8_t fmode, clean, read_only, rsv;
    uint16_t mode;
    int16_t unk1;
    int32_t block_size, n_backup;
    int64_t n_block, dinode_count, nd_block, dinode_block_count, superroot_ino;
};
static_assert(sizeof(PfsHeader) == 0x50);

struct PfscHeader {
    int32_t magic, unk4, unk8, block_sz;
    int64_t block_sz2, block_offsets;
    uint64_t data_start;
    int64_t data_length;
};
static_assert(sizeof(PfscHeader) == 0x30);

struct Inode {
    uint16_t mode, nlink;
    uint32_t flags;
    int64_t size, size_compressed;
    int64_t time_sec[4];
    uint32_t time_nsec[4];
    uint32_t uid, gid;
    uint64_t unk1, unk2;
    uint32_t blocks, loc;
};
static_assert(sizeof(Inode) == 0x68);

struct DirentHeader {
    int32_t ino, type, namelen, entsize;
};

struct Entry {
    uint32_t id, flags1, flags2, offset, size;
    uint8_t raw[32];
};

struct Item {
    std::string path;
    uint32_t inode;
    int32_t type;
};

uint32_t Be32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

uint64_t Be64(const uint8_t* p) {
    return uint64_t(Be32(p)) << 32 | Be32(p + 4);
}

PackageResult Fail(PackageResult::Code code, std::string detail) {
    return {code, std::move(detail)};
}

std::string EntryName(uint32_t id) {
    for (const auto& entry : kEntryNames) {
        if (entry.id == id) {
            return entry.name;
        }
    }
    return std::to_string(id);
}

bool IsSafeName(const std::string& name) {
    if (name.empty() || name == "." || name == "..") {
        return false;
    }
    return std::none_of(name.begin(), name.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x20 || c == '/' || c == '\\' || c == ':';
    });
}

using crypto::AesKey;
using crypto::AesMode;

// RSAES-PKCS1-v1_5 with a 2048-bit private key; the message starts with the 32-byte key it carries.
bool RsaDecrypt(const RsaKeyset& keyset, const uint8_t* cipher, std::array<uint8_t, 32>& out) {
    Bytes plain;
    if (!crypto::RsaDecryptPkcs1(keyset.modulus, keyset.prime1, keyset.prime2, cipher, plain) || plain.size() < out.size()) {
        return false;
    }
    std::copy_n(plain.begin(), out.size(), out.begin());
    return true;
}

// AES-128-CBC with the IV and key from SHA-256(entry || dk3), in place. A partial last block stays as it is.
bool DecryptWithIvKey(const uint8_t (&ivkey)[32], uint8_t* data, size_t size) {
    const size_t whole = size & ~size_t(15);
    if (whole == 0) {
        return true;
    }
    AesKey key;
    if (!key.Init(AesMode::kCbc, ivkey + 16)) {
        return false;
    }
    uint8_t iv[16];
    std::memcpy(iv, ivkey, sizeof(iv));
    return key.Decrypt(data, whole, iv);
}

bool WriteWholeFile(const fs::path& path, const uint8_t* data, size_t size) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    InstallFileWriter writer;
    if (!writer.Open(path)) {
        return false;
    }
    const bool wrote = size == 0 || writer.Write(data, size);
    const bool closed = writer.Close();
    return wrote && closed;
}

using Clock = std::chrono::steady_clock;

uint64_t NowNs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count());
}

double Seconds(uint64_t ns) {
    return double(ns) / 1e9;
}

void Mark(ExtractMonitor::Stage& stage, int activity) {
    const uint64_t now = NowNs();
    stage.cpu_ns.store(ThreadCpuNs(), std::memory_order_relaxed);
    stage.cpu_sampled_ns.store(now, std::memory_order_relaxed);
    stage.since_ns.store(now, std::memory_order_relaxed);
    stage.activity.store(activity, std::memory_order_release);
}

struct MarkOnExit {
    ExtractMonitor::Stage& stage;
    int activity;
    ~MarkOnExit() { Mark(stage, activity); }
};

// An unbounded hand-over queue; the number of buffers in flight is bounded by the pool the stages share.
template <class T>
class Channel {
public:
    bool Push(T value) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_) return false;
            queue_.push_back(std::move(value));
        }
        ready_.notify_one();
        return true;
    }
    // False once the channel is closed and drained, or aborted.
    bool Pop(T& value) {
        std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock, [&] { return !queue_.empty() || closed_; });
        if (queue_.empty()) return false;
        value = std::move(queue_.front());
        queue_.pop_front();
        return true;
    }
    void Close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        ready_.notify_all();
    }
    void Abort() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
            queue_.clear();
        }
        ready_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<T> queue_;
    bool closed_ = false;
};

// One zlib stream reused for every block, instead of the allocation uncompress makes for each.
class Inflater {
public:
    Inflater() {
        std::memset(&stream_, 0, sizeof(stream_));
        ok_ = inflateInit(&stream_) == Z_OK;
    }
    ~Inflater() {
        if (ok_) inflateEnd(&stream_);
    }
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;

    // One whole zlib stream into `out`; the rest of the block is zeroed, as with a block that inflates short.
    bool Block(const uint8_t* in, size_t in_size, uint8_t* out, size_t out_size) {
        if (!ok_ || inflateReset(&stream_) != Z_OK) return false;
        stream_.next_in = const_cast<Bytef*>(in);
        stream_.avail_in = uInt(in_size);
        stream_.next_out = out;
        stream_.avail_out = uInt(out_size);
        if (inflate(&stream_, Z_FINISH) != Z_STREAM_END) return false;
        std::memset(out + stream_.total_out, 0, out_size - size_t(stream_.total_out));
        return true;
    }

private:
    z_stream stream_;
    bool ok_ = false;
};

} // namespace

struct ExtractMonitor::Live {
    struct Slot {
        mutable std::mutex mutex;
        bool active = false;
        bool has_clock = false;
#ifdef _WIN32
        HANDLE handle = nullptr;
#else
        clockid_t clock_id{};
#endif
        uint64_t final_cpu_ns = 0;
        uint64_t final_at_ns = 0;
    };
    Slot slots[3];
};

namespace {

// Registers a stage thread's OS handle so the heartbeat thread can sample its live CPU clock safely.
class StageThreadScope {
public:
    StageThreadScope(ExtractMonitor& monitor, int index) : monitor_(monitor), index_(index) {
        if (!monitor_.live || index_ < 0 || index_ >= 3) return;
        ExtractMonitor::Live::Slot& slot = monitor_.live->slots[index_];
        std::lock_guard<std::mutex> lock(slot.mutex);
        slot.final_cpu_ns = 0;
        slot.final_at_ns = 0;
        slot.active = true;
#ifdef _WIN32
        slot.has_clock = DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &slot.handle,
                                         THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0) != 0;
        if (!slot.has_clock) slot.handle = nullptr;
#else
        slot.has_clock = pthread_getcpuclockid(pthread_self(), &slot.clock_id) == 0;
#endif
    }
    ~StageThreadScope() {
        if (!monitor_.live || index_ < 0 || index_ >= 3) return;
        ExtractMonitor::Live::Slot& slot = monitor_.live->slots[index_];
        std::lock_guard<std::mutex> lock(slot.mutex);
        slot.final_cpu_ns = ThreadCpuNs();
        slot.final_at_ns = NowNs();
        slot.active = false;
        slot.has_clock = false;
#ifdef _WIN32
        if (slot.handle) {
            CloseHandle(slot.handle);
            slot.handle = nullptr;
        }
#endif
    }
    StageThreadScope(const StageThreadScope&) = delete;
    StageThreadScope& operator=(const StageThreadScope&) = delete;

private:
    ExtractMonitor& monitor_;
    int index_;
};

} // namespace

ExtractMonitor::ExtractMonitor() : live(std::make_unique<Live>()) {}
ExtractMonitor::~ExtractMonitor() = default;

uint64_t ExtractMonitor::SampleStageCpuNs(int stage_index, uint64_t* sampled_at_ns) const {
    if (stage_index < 0 || stage_index >= 3) {
        if (sampled_at_ns) *sampled_at_ns = 0;
        return 0;
    }
    if (live) {
        const Live::Slot& slot = live->slots[stage_index];
        std::lock_guard<std::mutex> lock(slot.mutex);
        if (slot.active && slot.has_clock) {
#ifdef _WIN32
            FILETIME created, exited, kernel, user;
            if (GetThreadTimes(slot.handle, &created, &exited, &kernel, &user)) {
                const auto ticks = [](const FILETIME& t) {
                    return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime;
                };
                if (sampled_at_ns) *sampled_at_ns = NowNs();
                return (ticks(kernel) + ticks(user)) * 100;
            }
#else
            timespec ts{};
            if (clock_gettime(slot.clock_id, &ts) == 0) {
                if (sampled_at_ns) *sampled_at_ns = NowNs();
                return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
            }
#endif
        } else if (slot.final_at_ns != 0) {
            if (sampled_at_ns) *sampled_at_ns = slot.final_at_ns;
            return slot.final_cpu_ns;
        }
    }
    const Stage& st = stage_index == 0 ? read : stage_index == 1 ? decode : write;
    if (sampled_at_ns) *sampled_at_ns = st.cpu_sampled_ns.load(std::memory_order_relaxed);
    return st.cpu_ns.load(std::memory_order_relaxed);
}

bool WriteAllWith(const uint8_t* data, size_t size,
                  const std::function<int64_t(const uint8_t*, size_t, int&)>& write_fn, WriteChunkStats* stats,
                  int* out_err, bool retry_eintr) {
    size_t remaining = size;
    const uint8_t* p = data;
    while (remaining > 0) {
        int err = 0;
        const uint64_t began = NowNs();
        const int64_t n = write_fn(p, remaining, err);
        const uint64_t elapsed = NowNs() - began;
        if (stats) {
            ++stats->syscalls;
            stats->syscall_ns += elapsed;
        }
        if (n < 0) {
            if (retry_eintr && err == EINTR) {
                continue;
            }
            if (out_err) *out_err = err;
            return false;
        }
        if (n == 0) {
            if (out_err) *out_err = ENOSPC;
            return false;
        }
        if (uint64_t(n) > remaining) {
            if (out_err) *out_err = EIO;
            return false;
        }
        p += size_t(n);
        remaining -= size_t(n);
    }
    return true;
}

struct InstallFileWriter::Handle {
#ifdef _WIN32
    HANDLE fd = INVALID_HANDLE_VALUE;
#else
    int fd = -1;
#endif
};

InstallFileWriter::InstallFileWriter() : handle_(std::make_unique<Handle>()) {}

InstallFileWriter::~InstallFileWriter() {
    Close();
}

bool InstallFileWriter::IsOpen() const {
#ifdef _WIN32
    return handle_ && handle_->fd != INVALID_HANDLE_VALUE;
#else
    return handle_ && handle_->fd >= 0;
#endif
}

bool InstallFileWriter::Open(const fs::path& path, std::string* error) {
    Close();
#ifdef _WIN32
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (error) *error = "CreateFileW error " + std::to_string(GetLastError());
        return false;
    }
    handle_->fd = h;
    return true;
#else
    int fd = -1;
    do {
        fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        if (error) *error = std::strerror(errno);
        return false;
    }
    handle_->fd = fd;
    return true;
#endif
}

bool InstallFileWriter::Write(const uint8_t* data, size_t size, WriteChunkStats* stats, std::string* error) {
    if (!IsOpen()) {
        if (error) *error = "file is not open";
        return false;
    }
    int err = 0;
#ifdef _WIN32
    const HANDLE h = handle_->fd;
    const bool ok = WriteAllWith(
        data, size,
        [h](const uint8_t* ptr, size_t rem, int& out_err) -> int64_t {
            const DWORD want = DWORD(std::min<size_t>(rem, 0x7fff0000u));
            DWORD wrote = 0;
            if (!WriteFile(h, ptr, want, &wrote, nullptr)) {
                out_err = int(GetLastError());
                return -1;
            }
            return int64_t(wrote);
        },
        stats, &err, false);
    if (!ok && error) *error = "WriteFile error " + std::to_string(err);
    return ok;
#else
    const int fd = handle_->fd;
    const bool ok = WriteAllWith(
        data, size,
        [fd](const uint8_t* ptr, size_t rem, int& out_err) -> int64_t {
            const size_t want = std::min<size_t>(rem, 0x7ffff000u);
            const ssize_t n = ::write(fd, ptr, want);
            if (n < 0) {
                out_err = errno;
                return -1;
            }
            return int64_t(n);
        },
        stats, &err, true);
    if (!ok && error) *error = std::strerror(err);
    return ok;
#endif
}

bool InstallFileWriter::Flush(uint64_t* elapsed_ns, std::string* error) {
    if (elapsed_ns) *elapsed_ns = 0;
    if (!IsOpen()) {
        if (error) *error = "file is not open";
        return false;
    }
    return true;
}

bool InstallFileWriter::Sync(uint64_t* elapsed_ns, std::string* error) {
    if (!IsOpen()) {
        if (error) *error = "file is not open";
        return false;
    }
    const uint64_t began = NowNs();
#ifdef _WIN32
    const bool ok = FlushFileBuffers(handle_->fd) != 0;
    if (elapsed_ns) *elapsed_ns = NowNs() - began;
    if (!ok && error) *error = "FlushFileBuffers error " + std::to_string(GetLastError());
    return ok;
#else
    int rc = 0;
    do {
        rc = ::fsync(handle_->fd);
    } while (rc != 0 && errno == EINTR);
    if (elapsed_ns) *elapsed_ns = NowNs() - began;
    if (rc != 0 && error) *error = std::strerror(errno);
    return rc == 0;
#endif
}

bool InstallFileWriter::Close(uint64_t* elapsed_ns, std::string* error) {
    if (elapsed_ns) *elapsed_ns = 0;
    if (!IsOpen()) {
        return true;
    }
    const uint64_t began = NowNs();
#ifdef _WIN32
    const HANDLE h = handle_->fd;
    handle_->fd = INVALID_HANDLE_VALUE;
    const bool ok = CloseHandle(h) != 0;
    if (elapsed_ns) *elapsed_ns = NowNs() - began;
    if (!ok && error) *error = "CloseHandle error " + std::to_string(GetLastError());
    return ok;
#else
    const int fd = handle_->fd;
    handle_->fd = -1;
    const int rc = ::close(fd);
    if (elapsed_ns) *elapsed_ns = NowNs() - began;
    if (rc != 0 && error) *error = std::strerror(errno);
    return rc == 0;
#endif
}

struct Package::Impl {
    std::ifstream file;
#ifndef _WIN32
    int fd = -1; // a descriptor the package was opened from, read with pread instead of `file`
    ~Impl() {
        if (fd >= 0) close(fd);
    }
#endif
    uint64_t file_size = 0;
    std::string content_id, sfo;
    std::vector<Entry> entries;
    uint64_t pfs_offset = 0, pfs_size = 0, pfs_cache_size = 0;
    std::array<uint8_t, 32> dk3{}, ekpfs{};
    AesKey data_key, tweak_key;
    uint64_t pfsc_offset = 0, num_blocks = 0;
    std::vector<uint64_t> sector_map;
    std::vector<Inode> inodes;
    std::vector<Item> items;
    uint64_t total = 0;
    size_t files = 0;
    Bytes buffer, tweaks;

    const Entry* Find(uint32_t id) const {
        for (const Entry& entry : entries) {
            if (entry.id == id) {
                return &entry;
            }
        }
        return nullptr;
    }

    bool ReadAt(uint64_t offset, void* data, size_t size, uint64_t* calls = nullptr) {
        if (offset > file_size || size > file_size - offset) {
            return false;
        }
#ifndef _WIN32
        if (fd >= 0) {
            auto* out = static_cast<char*>(data);
            while (size > 0) {
                const ssize_t n = pread(fd, out, size, off_t(offset));
                if (calls) ++*calls;
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) return false;
                out += n, offset += uint64_t(n), size -= size_t(n);
            }
            return true;
        }
#endif
        if (calls) ++*calls;
        file.clear();
        file.seekg(std::streamoff(offset));
        return file.read(static_cast<char*>(data), std::streamsize(size)).gcount() == std::streamsize(size);
    }

    bool IvKey(const Entry& entry, uint8_t (&ivkey)[32]) const {
        uint8_t input[64];
        std::memcpy(input, entry.raw, 32);
        std::memcpy(input + 32, dk3.data(), 32);
        return crypto::Sha256(input, sizeof(input), ivkey);
    }

    // The sectors of the outer image that cover [offset, offset + size), and where `offset` falls in them.
    struct Span {
        uint64_t start = 0;
        size_t length = 0, skip = 0;
    };
    bool PlanSpan(uint64_t offset, uint64_t size, Span& span) const {
        const uint64_t start = offset & ~(kXtsSectorSize - 1);
        const uint64_t end = (offset + size + kXtsSectorSize - 1) & ~(kXtsSectorSize - 1);
        if (end > pfs_size || end <= start) {
            return false;
        }
        span = {start, size_t(end - start), size_t(offset - start)};
        return true;
    }

    // The outer PFS image: AES-XTS over 0x1000-byte sectors numbered from the start of the image (decryptPFS).
    const uint8_t* ReadPfs(uint64_t offset, uint64_t size) {
        Span span;
        if (!PlanSpan(offset, size, span)) {
            return nullptr;
        }
        buffer.resize(span.length);
        if (!ReadAt(pfs_offset + span.start, buffer.data(), span.length) ||
            !XtsDecrypt(data_key, tweak_key, span.start / kXtsSectorSize, buffer.data(), span.length, tweaks)) {
            return nullptr;
        }
        return buffer.data() + span.skip;
    }

    bool BlockRange(uint64_t first, uint64_t count, uint64_t& low, uint64_t& high) const {
        if (count == 0 || first > num_blocks || count > num_blocks - first) {
            return false;
        }
        low = sector_map[first];
        high = sector_map[first + count];
        return high >= low;
    }

    // Inner PFS blocks [first, first + count): zlib when shorter than a block, stored otherwise (DecompressPFSC).
    // `data` holds the decrypted bytes from the compressed offset `low` on; `out` has room for the whole blocks.
    bool InflateBlocks(Inflater& inflater, uint64_t first, uint64_t count, const uint8_t* data, uint64_t low, uint8_t* out,
                       uint64_t* stored, uint64_t* deflated) const {
        for (uint64_t b = 0; b < count; ++b) {
            const uint64_t from = sector_map[first + b], to = sector_map[first + b + 1];
            if (to < from || to - from > kBlockSize) {
                return false;
            }
            uint8_t* dest = out + b * kBlockSize;
            if (to - from == kBlockSize) {
                std::memcpy(dest, data + (from - low), kBlockSize);
                if (stored) ++*stored;
                continue;
            }
            if (!inflater.Block(data + (from - low), size_t(to - from), dest, kBlockSize)) {
                return false;
            }
            if (deflated) ++*deflated;
        }
        return true;
    }

    bool ReadBlocks(uint64_t first, uint64_t count, Bytes& out) {
        uint64_t low, high;
        if (!BlockRange(first, count, low, high)) {
            return false;
        }
        const uint8_t* data = ReadPfs(pfsc_offset + low, high - low);
        if (!data) {
            return false;
        }
        out.resize(size_t(count * kBlockSize));
        Inflater inflater;
        return InflateBlocks(inflater, first, count, data, low, out.data(), nullptr, nullptr);
    }

    bool ReadDir(uint32_t ino, std::vector<Item>& out) {
        if (ino >= inodes.size()) {
            return false;
        }
        Bytes data;
        if (!ReadBlocks(inodes[ino].loc, inodes[ino].blocks, data)) {
            return false;
        }
        for (size_t block = 0; block < data.size(); block += kBlockSize) {
            const size_t end = block + kBlockSize;
            for (size_t at = block; at + sizeof(DirentHeader) <= end;) {
                DirentHeader dirent;
                std::memcpy(&dirent, &data[at], sizeof(dirent));
                if (dirent.ino == 0 || dirent.entsize <= 0) {
                    break;
                }
                if (dirent.namelen < 0 || size_t(dirent.namelen) > end - at - sizeof(dirent)) {
                    return false;
                }
                out.push_back({std::string(reinterpret_cast<const char*>(&data[at + sizeof(dirent)]),
                                           size_t(dirent.namelen)),
                               uint32_t(dirent.ino), dirent.type});
                at += size_t(dirent.entsize);
            }
        }
        return true;
    }

    // One unit of the extraction pipeline: a directory, an empty file, or up to kChunkBlocks blocks of a file.
    struct Slot {
        enum Kind { kDirectory, kFile } kind = kFile;
        size_t item = 0;
        bool begin = false; // the first slot of its directory or file
        uint64_t first_block = 0, blocks = 0, length = 0, low = 0;
        Span span;
        Bytes raw, out;
        uint64_t read_ns = 0, decrypt_ns = 0, inflate_ns = 0;
        uint64_t read_bytes = 0, read_calls = 0, stored = 0, deflated = 0;
    };
    struct Cursor {
        size_t item = 0;
        uint64_t offset = 0, block = 0;
        uint64_t emitted_bytes = 0;
        uint64_t max_bytes = 0;
    };

    // The next unit of work in package order, false at the end. Buffers of `slot` are kept.
    bool NextSlot(Cursor& cursor, Slot& slot) const {
        if (cursor.max_bytes > 0 && cursor.emitted_bytes >= cursor.max_bytes) {
            return false;
        }
        if (cursor.item >= items.size()) {
            return false;
        }
        const Item& item = items[cursor.item];
        slot.item = cursor.item;
        slot.kind = item.type == kPfsDir ? Slot::kDirectory : Slot::kFile;
        slot.begin = cursor.offset == 0 && cursor.block == 0;
        slot.first_block = slot.blocks = slot.length = slot.low = 0;
        slot.read_ns = slot.decrypt_ns = slot.inflate_ns = 0;
        slot.read_bytes = slot.read_calls = slot.stored = slot.deflated = 0;
        if (slot.kind == Slot::kDirectory) {
            ++cursor.item;
            return true;
        }
        const Inode& node = inodes[item.inode];
        const uint64_t size = uint64_t(node.size);
        if (size == 0) {
            ++cursor.item;
            return true;
        }
        slot.first_block = node.loc + cursor.block;
        slot.blocks = std::min<uint64_t>(kChunkBlocks, node.blocks - cursor.block);
        slot.length = std::min<uint64_t>(size - cursor.offset, slot.blocks * kBlockSize);
        if (cursor.max_bytes > 0) {
            const uint64_t budget = cursor.max_bytes - cursor.emitted_bytes;
            if (slot.length > budget) {
                slot.length = budget;
                slot.blocks = (slot.length + kBlockSize - 1) / kBlockSize;
            }
            cursor.emitted_bytes += slot.length;
        }
        cursor.block += slot.blocks;
        cursor.offset += slot.length;
        if (cursor.offset >= size) {
            ++cursor.item;
            cursor.offset = cursor.block = 0;
        }
        return true;
    }

    PackageResult ReadSlot(Slot& slot) {
        if (slot.blocks == 0) {
            return {};
        }
        uint64_t low, high;
        if (!BlockRange(slot.first_block, slot.blocks, low, high) || !PlanSpan(pfsc_offset + low, high - low, slot.span)) {
            return Fail(PackageResult::kReadFailed, "cannot read " + items[slot.item].path);
        }
        slot.low = low;
        slot.raw.resize(slot.span.length);
        const uint64_t began = NowNs();
        const bool ok = ReadAt(pfs_offset + slot.span.start, slot.raw.data(), slot.span.length, &slot.read_calls);
        slot.read_ns = NowNs() - began;
        slot.read_bytes = slot.span.length;
        return ok ? PackageResult{} : Fail(PackageResult::kReadFailed, "cannot read " + items[slot.item].path);
    }

    PackageResult DecodeSlot(Slot& slot, Inflater& inflater, ExtractMonitor::Stage& stage) {
        if (slot.blocks == 0) {
            return {};
        }
        Mark(stage, ExtractMonitor::kDecrypting);
        uint64_t began = NowNs();
        if (!XtsDecrypt(data_key, tweak_key, slot.span.start / kXtsSectorSize, slot.raw.data(), slot.span.length, tweaks)) {
            return Fail(PackageResult::kReadFailed, "cannot decrypt " + items[slot.item].path);
        }
        slot.decrypt_ns = NowNs() - began;
        slot.out.resize(size_t(slot.blocks * kBlockSize));
        Mark(stage, ExtractMonitor::kInflating);
        began = NowNs();
        if (!InflateBlocks(inflater, slot.first_block, slot.blocks, slot.raw.data() + slot.span.skip, slot.low,
                           slot.out.data(), &slot.stored, &slot.deflated)) {
            return Fail(PackageResult::kReadFailed, "cannot read " + items[slot.item].path);
        }
        slot.inflate_ns = NowNs() - began;
        return {};
    }

    // Every item of the package into `out`: read, decrypt/inflate and write as three stages. The pipelined form runs the
    // first two in their own threads with three buffers in flight; both forms write in the calling thread, which is
    // the only one that calls back.
    PackageResult RunExtract(const fs::path& out, const std::function<bool(uint64_t, uint64_t)>& progress,
                             const std::function<void(const std::string&)>& file_started, const ExtractOptions& options) {
        const uint64_t began_ns = NowNs();
        uint64_t last_interval_ns = began_ns, done = 0, file_began_ns = 0;
        const uint64_t effective_total = options.max_bytes > 0 ? std::min(options.max_bytes, total) : total;
        const bool use_direct = options.writer_mode == ExtractWriterMode::kDirect;
        InstallFileWriter direct_file;
        std::ofstream stream_file;
        bool file_open = false;
        ExtractStats current, totals;
        ExtractMonitor own_monitor;
        ExtractMonitor& monitor = options.monitor ? *options.monitor : own_monitor;
        monitor.pipelined = options.pipelined;
        monitor.running = true;
        struct Stopped {
            ExtractMonitor& monitor;
            ~Stopped() { monitor.running = false; }
        } stopped{monitor};

        PackageResult failure;
        std::mutex failure_mutex;
        Channel<std::unique_ptr<Slot>> free_slots, raw_slots, ready_slots;
        const auto abort_all = [&] {
            free_slots.Abort();
            raw_slots.Abort();
            ready_slots.Abort();
        };
        const auto fail = [&](PackageResult result) {
            {
                std::lock_guard<std::mutex> lock(failure_mutex);
                if (failure.ok()) failure = std::move(result);
            }
            abort_all();
        };

        const auto close_file = [&]() -> PackageResult {
            if (!file_open) {
                return {};
            }
            file_open = false;
            uint64_t flush_close_ns = 0;
            std::string error;
            bool ok = false;
            if (use_direct) {
                ok = direct_file.Close(&flush_close_ns, &error);
            } else {
                const uint64_t t0 = NowNs();
                const bool flushed = bool(stream_file.flush());
                stream_file.close();
                flush_close_ns = NowNs() - t0;
                ok = flushed && !stream_file.fail();
            }
            const double flush_s = Seconds(flush_close_ns);
            current.write_flush_sync_seconds += flush_s;
            current.write_seconds += flush_s;
            totals.write_flush_sync_seconds += flush_s;
            totals.write_seconds += flush_s;
            if (!ok) {
                return Fail(PackageResult::kWriteFailed,
                            "cannot write " + current.path + (error.empty() ? "" : ": " + error));
            }
            current.seconds = Seconds(NowNs() - file_began_ns);
            if (options.file_done) options.file_done(current);
            return {};
        };
        struct WriteTimings {
            uint64_t syscalls = 0;
            uint64_t syscall_ns = 0;
            uint64_t userspace_ns = 0;
            uint64_t hash_ns = 0;
            uint64_t memcpy_ns = 0;
            uint64_t flush_sync_ns = 0;
            uint64_t queue_wait_ns = 0;
            uint64_t progress_ns = 0;
        };
        const auto add = [](ExtractStats& to, const Slot& slot, const WriteTimings& w) {
            to.packed_bytes += slot.read_bytes;
            to.unpacked_bytes += slot.length;
            to.read_calls += slot.read_calls;
            to.write_calls += slot.length ? 1 : 0;
            to.write_syscalls += w.syscalls;
            to.stored_blocks += slot.stored;
            to.deflated_blocks += slot.deflated;
            to.read_seconds += Seconds(slot.read_ns);
            to.decrypt_seconds += Seconds(slot.decrypt_ns);
            to.inflate_seconds += Seconds(slot.inflate_ns);
            const double syscall_s = Seconds(w.syscall_ns);
            const double userspace_s = Seconds(w.userspace_ns);
            const double hash_s = Seconds(w.hash_ns);
            const double memcpy_s = Seconds(w.memcpy_ns);
            const double flush_s = Seconds(w.flush_sync_ns);
            const double queue_s = Seconds(w.queue_wait_ns);
            const double progress_s = Seconds(w.progress_ns);
            to.write_syscall_seconds += syscall_s;
            to.write_userspace_seconds += userspace_s;
            to.write_hash_seconds += hash_s;
            to.write_memcpy_seconds += memcpy_s;
            to.write_flush_sync_seconds += flush_s;
            to.write_queue_wait_seconds += queue_s;
            to.write_progress_seconds += progress_s;
            to.write_seconds += syscall_s + userspace_s + hash_s + memcpy_s + flush_s + progress_s;
        };
        const auto write_slot = [&](Slot& slot, uint64_t queue_wait_ns) -> PackageResult {
            const Item& item = items[slot.item];
            const fs::path target = out / PathFromUtf8(item.path);
            if (slot.begin) {
                if (PackageResult closed = close_file(); !closed.ok()) {
                    return closed;
                }
            }
            const uint64_t slot_began_ns = NowNs();
            WriteTimings w;
            w.queue_wait_ns = queue_wait_ns;
            if (slot.begin) {
                std::error_code ec;
                fs::create_directories(slot.kind == Slot::kDirectory ? target : target.parent_path(), ec);
                if (ec) {
                    return Fail(PackageResult::kWriteFailed, "cannot create " + Utf8(target) + ": " + ec.message());
                }
                if (slot.kind == Slot::kDirectory) {
                    return {};
                }
                if (file_started) {
                    const uint64_t cb_began = NowNs();
                    file_started(item.path);
                    w.progress_ns += NowNs() - cb_began;
                }
                std::string error;
                bool opened = false;
                if (use_direct) {
                    opened = direct_file.Open(target, &error);
                } else {
                    stream_file.clear();
                    stream_file.open(target, std::ios::binary | std::ios::trunc);
                    opened = bool(stream_file);
                }
                if (!opened) {
                    return Fail(PackageResult::kWriteFailed,
                                "cannot create " + Utf8(target) + (error.empty() ? "" : ": " + error));
                }
                file_open = true;
                current = {};
                current.path = item.path;
                file_began_ns = NowNs();
            }
            if (slot.length) {
                std::string error;
                bool ok = false;
                if (use_direct) {
                    WriteChunkStats chunk_stats;
                    ok = direct_file.Write(slot.out.data(), size_t(slot.length), &chunk_stats, &error);
                    w.syscalls = chunk_stats.syscalls;
                    w.syscall_ns = chunk_stats.syscall_ns;
                } else {
                    const uint64_t t0 = NowNs();
                    ok = bool(stream_file.write(reinterpret_cast<const char*>(slot.out.data()), std::streamsize(slot.length)));
                    w.syscall_ns = NowNs() - t0;
                    w.syscalls = 1;
                }
                if (!ok) {
                    return Fail(PackageResult::kWriteFailed,
                                "cannot write " + Utf8(target) + (error.empty() ? "" : ": " + error));
                }
            }
            done += slot.length;
            monitor.written.store(done, std::memory_order_relaxed);
            if (progress) {
                const uint64_t cb_began = NowNs();
                const bool keep_going = progress(done, effective_total);
                w.progress_ns += NowNs() - cb_began;
                if (!keep_going) {
                    return Fail(PackageResult::kCancelled, {});
                }
            }
            const uint64_t slot_total_ns = NowNs() - slot_began_ns;
            const uint64_t accounted_ns = w.syscall_ns + w.hash_ns + w.memcpy_ns + w.flush_sync_ns + w.progress_ns;
            w.userspace_ns = slot_total_ns > accounted_ns ? slot_total_ns - accounted_ns : 0;
            add(current, slot, w);
            add(totals, slot, w);
            if (options.interval && Seconds(NowNs() - last_interval_ns) >= options.interval_seconds) {
                const uint64_t cb_began = NowNs();
                last_interval_ns = cb_began;
                totals.seconds = Seconds(last_interval_ns - began_ns);
                options.interval(totals);
                const double interval_cb_s = Seconds(NowNs() - cb_began);
                current.write_progress_seconds += interval_cb_s;
                current.write_seconds += interval_cb_s;
                totals.write_progress_seconds += interval_cb_s;
                totals.write_seconds += interval_cb_s;
            }
            return {};
        };

        if (!options.pipelined) {
            StageThreadScope write_scope(monitor, 2);
            MarkOnExit read_done{monitor.read, ExtractMonitor::kDone}, decode_done{monitor.decode, ExtractMonitor::kDone},
                write_done{monitor.write, ExtractMonitor::kDone};
            Slot slot;
            Cursor cursor;
            cursor.max_bytes = options.max_bytes;
            Inflater inflater;
            while (NextSlot(cursor, slot)) {
                Mark(monitor.read, ExtractMonitor::kReading);
                PackageResult result = ReadSlot(slot);
                Mark(monitor.read, ExtractMonitor::kIdle);
                if (result.ok()) result = DecodeSlot(slot, inflater, monitor.decode);
                Mark(monitor.decode, ExtractMonitor::kIdle);
                Mark(monitor.write, ExtractMonitor::kWriting);
                if (result.ok()) result = write_slot(slot, 0);
                Mark(monitor.write, ExtractMonitor::kIdle);
                if (!result.ok()) {
                    return result;
                }
                ++monitor.read.chunks, ++monitor.decode.chunks, ++monitor.write.chunks;
            }
            return close_file();
        }

        for (int i = 0; i < kExtractSlotsInFlight; ++i) {
            free_slots.Push(std::make_unique<Slot>());
        }
        std::thread reader([&] {
            StageThreadScope scope(monitor, 0);
            MarkOnExit done{monitor.read, ExtractMonitor::kDone};
            try {
                Cursor cursor;
                cursor.max_bytes = options.max_bytes;
                std::unique_ptr<Slot> slot;
                for (;;) {
                    Mark(monitor.read, ExtractMonitor::kWaitingForBuffer);
                    if (!free_slots.Pop(slot) || !NextSlot(cursor, *slot)) {
                        break;
                    }
                    Mark(monitor.read, ExtractMonitor::kReading);
                    if (PackageResult result = ReadSlot(*slot); !result.ok()) {
                        return fail(std::move(result));
                    }
                    ++monitor.read.chunks;
                    ++monitor.raw_queued;
                    if (!raw_slots.Push(std::move(slot))) {
                        return;
                    }
                }
            } catch (...) {
                return fail(Fail(PackageResult::kReadFailed, "out of memory while reading"));
            }
            raw_slots.Close();
        });
        std::thread decoder([&] {
            StageThreadScope scope(monitor, 1);
            MarkOnExit done{monitor.decode, ExtractMonitor::kDone};
            try {
                Inflater inflater;
                std::unique_ptr<Slot> slot;
                for (;;) {
                    Mark(monitor.decode, ExtractMonitor::kWaitingForData);
                    if (!raw_slots.Pop(slot)) {
                        break;
                    }
                    --monitor.raw_queued;
                    if (PackageResult result = DecodeSlot(*slot, inflater, monitor.decode); !result.ok()) {
                        return fail(std::move(result));
                    }
                    ++monitor.decode.chunks;
                    ++monitor.ready_queued;
                    if (!ready_slots.Push(std::move(slot))) {
                        return;
                    }
                }
            } catch (...) {
                return fail(Fail(PackageResult::kReadFailed, "out of memory while decoding"));
            }
            ready_slots.Close();
        });
        try {
            StageThreadScope scope(monitor, 2);
            MarkOnExit done{monitor.write, ExtractMonitor::kDone};
            std::unique_ptr<Slot> slot;
            for (;;) {
                Mark(monitor.write, ExtractMonitor::kWaitingForData);
                const uint64_t wait_began = NowNs();
                if (!ready_slots.Pop(slot)) {
                    break;
                }
                const uint64_t wait_ns = NowNs() - wait_began;
                --monitor.ready_queued;
                Mark(monitor.write, ExtractMonitor::kWriting);
                if (PackageResult result = write_slot(*slot, wait_ns); !result.ok()) {
                    fail(std::move(result));
                    break;
                }
                ++monitor.write.chunks;
                free_slots.Push(std::move(slot));
            }
        } catch (...) {
            fail(Fail(PackageResult::kWriteFailed, "unexpected error while writing"));
        }
        abort_all();
        reader.join();
        decoder.join();
        if (!failure.ok()) {
            return failure;
        }
        return close_file();
    }
};

const char* ExtractActivityName(int activity) {
    switch (activity) {
    case ExtractMonitor::kIdle: return "idle";
    case ExtractMonitor::kWaitingForBuffer: return "waiting for a free buffer";
    case ExtractMonitor::kWaitingForData: return "waiting for data";
    case ExtractMonitor::kReading: return "reading";
    case ExtractMonitor::kDecrypting: return "decrypting";
    case ExtractMonitor::kInflating: return "inflating";
    case ExtractMonitor::kWriting: return "writing";
    case ExtractMonitor::kDone: return "done";
    }
    return "unknown";
}

uint64_t ExtractClockNs() {
    return NowNs();
}

uint64_t ThreadCpuNs() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) {
        return 0;
    }
    const auto ticks = [](const FILETIME& time) {
        return (uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    return (ticks(kernel) + ticks(user)) * 100;
#else
    timespec now{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now) != 0) {
        return 0;
    }
    return uint64_t(now.tv_sec) * 1000000000ull + uint64_t(now.tv_nsec);
#endif
}

uint64_t ProcessCpuNs() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        return 0;
    }
    const auto ticks = [](const FILETIME& time) {
        return (uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    return (ticks(kernel) + ticks(user)) * 100;
#else
    timespec now{};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now) != 0) {
        return 0;
    }
    return uint64_t(now.tv_sec) * 1000000000ull + uint64_t(now.tv_nsec);
#endif
}

uint64_t BootClockNs() {
#ifdef __linux__
    timespec now{};
    if (clock_gettime(CLOCK_BOOTTIME, &now) != 0) {
        return 0;
    }
    return uint64_t(now.tv_sec) * 1000000000ull + uint64_t(now.tv_nsec);
#else
    return 0;
#endif
}

bool ExtractCompiledOptimized() {
#ifdef __OPTIMIZE__
    return true;
#else
    return false;
#endif
}

Package::Package() : impl_(std::make_unique<Impl>()) {}
Package::~Package() = default;

std::vector<PackageFile> Package::Files() const {
    std::vector<PackageFile> files;
    for (const Item& item : impl_->items) {
        if (item.type == kPfsFile && item.inode < impl_->inodes.size()) {
            files.push_back({item.path, uint64_t(std::max<int64_t>(impl_->inodes[item.inode].size, 0))});
        }
    }
    return files;
}

PackageResult Package::ReadFile(const std::string& path, uint64_t max_bytes, std::vector<uint8_t>& out) {
    Impl& p = *impl_;
    out.clear();
    const auto item = std::find_if(p.items.begin(), p.items.end(),
                                   [&](const Item& candidate) { return candidate.type == kPfsFile && candidate.path == path; });
    if (item == p.items.end() || item->inode >= p.inodes.size()) {
        return Fail(PackageResult::kIncomplete, path + " is not in the package");
    }
    const Inode& node = p.inodes[item->inode];
    if (node.size < 0 || uint64_t(node.size) > max_bytes) {
        return Fail(PackageResult::kIncomplete, path + " is too large to read");
    }
    out.reserve(size_t(node.size));
    Bytes chunk;
    uint64_t remaining = uint64_t(node.size);
    for (uint64_t block = 0; remaining > 0; block += kChunkBlocks) {
        if (!p.ReadBlocks(node.loc + block, std::min<uint64_t>(kChunkBlocks, node.blocks - block), chunk)) {
            out.clear();
            return Fail(PackageResult::kReadFailed, "cannot read " + path);
        }
        const uint64_t length = std::min<uint64_t>(remaining, chunk.size());
        out.insert(out.end(), chunk.begin(), chunk.begin() + std::ptrdiff_t(length));
        remaining -= length;
    }
    return {};
}

PackageResult Package::ReadFileRange(const std::string& path, uint64_t offset, size_t length, std::vector<uint8_t>& out) {
    Impl& p = *impl_;
    out.clear();
    const auto item = std::find_if(p.items.begin(), p.items.end(),
                                   [&](const Item& candidate) { return candidate.type == kPfsFile && candidate.path == path; });
    if (item == p.items.end() || item->inode >= p.inodes.size()) {
        return Fail(PackageResult::kIncomplete, path + " is not in the package");
    }
    const Inode& node = p.inodes[item->inode];
    if (node.size < 0 || offset > uint64_t(node.size) || length > uint64_t(node.size) - offset) {
        return Fail(PackageResult::kIncomplete, "range outside " + path);
    }
    out.reserve(length);
    Bytes chunk;
    uint64_t at = offset;
    while (out.size() < length) {
        const uint64_t block = at / kBlockSize;
        const uint64_t count = std::min<uint64_t>(kChunkBlocks, node.blocks - block);
        if (!p.ReadBlocks(node.loc + block, count, chunk)) {
            out.clear();
            return Fail(PackageResult::kReadFailed, "cannot read " + path);
        }
        const uint64_t skip = at - block * kBlockSize;
        const uint64_t take = std::min<uint64_t>(length - out.size(), chunk.size() - skip);
        out.insert(out.end(), chunk.begin() + std::ptrdiff_t(skip), chunk.begin() + std::ptrdiff_t(skip + take));
        at += take;
    }
    return {};
}

const std::string& Package::content_id() const {
    return impl_->content_id;
}
const std::string& Package::sfo() const {
    return impl_->sfo;
}
uint64_t Package::total_bytes() const {
    return impl_->total;
}
size_t Package::file_count() const {
    return impl_->files;
}

PackageResult Package::Open(const fs::path& path) {
    Impl& p = *impl_;
    std::error_code ec;
    p.file_size = fs::file_size(path, ec);
    p.file.open(path, std::ios::binary);
    if (ec || !p.file) {
        return Fail(PackageResult::kReadFailed, "cannot open " + Utf8(path));
    }
    return ReadHeader(Utf8(path));
}

#ifndef _WIN32
PackageResult Package::OpenDescriptor(int fd, const std::string& name) {
    Impl& p = *impl_;
    struct stat info {};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        return Fail(PackageResult::kReadFailed, name + " is not a seekable file");
    }
    p.fd = dup(fd);
    if (p.fd < 0) {
        return Fail(PackageResult::kReadFailed, "cannot duplicate the descriptor of " + name);
    }
    p.file_size = uint64_t(info.st_size);
    return ReadHeader(name);
}
#endif

PackageResult Package::ReadHeader(const std::string& name) {
    Impl& p = *impl_;
    uint8_t header[0x1000];
    if (p.file_size < sizeof(header) || !p.ReadAt(0, header, sizeof(header)) || Be32(header) != kPkgMagic) {
        return Fail(PackageResult::kNotPackage, name);
    }
    const char* content_id = reinterpret_cast<const char*>(header + 0x40);
    p.content_id.assign(content_id, strnlen(content_id, 0x24));
    const uint32_t entry_count = Be32(header + 0x10), table_offset = Be32(header + 0x18);
    const uint64_t content_offset = Be64(header + 0x30), content_size = Be64(header + 0x38);
    p.pfs_offset = Be64(header + 0x410);
    p.pfs_size = Be64(header + 0x418);
    const uint64_t pkg_size = Be64(header + 0x430);
    p.pfs_cache_size = Be32(header + 0x43C);

    // A download that stopped early is shorter than the size the header records.
    if (pkg_size > p.file_size) {
        return Fail(PackageResult::kIncomplete,
                    "package has " + std::to_string(p.file_size) + " of " + std::to_string(pkg_size) + " bytes");
    }
    if (content_offset + content_size > pkg_size || p.pfs_offset > p.file_size ||
        p.pfs_size > p.file_size - p.pfs_offset || entry_count > kMaxEntries) {
        return Fail(PackageResult::kReadFailed, "inconsistent package header");
    }

    Bytes table(size_t(entry_count) * 32);
    if (!p.ReadAt(table_offset, table.data(), table.size())) {
        return Fail(PackageResult::kReadFailed, "cannot read the entry table");
    }
    for (uint32_t i = 0; i < entry_count; ++i) {
        const uint8_t* raw = &table[size_t(i) * 32];
        Entry entry{Be32(raw), Be32(raw + 8), Be32(raw + 12), Be32(raw + 16), Be32(raw + 20), {}};
        std::memcpy(entry.raw, raw, sizeof(entry.raw));
        if (uint64_t(entry.offset) + entry.size > p.file_size) {
            return Fail(PackageResult::kReadFailed, "entry " + std::to_string(entry.id) + " is outside the package");
        }
        p.entries.push_back(entry);
    }
    const Entry* sfo = p.Find(kParamSfo);
    if (!sfo) {
        return Fail(PackageResult::kNotPackage, "package has no param.sfo");
    }
    p.sfo.resize(sfo->size);
    if (!p.ReadAt(sfo->offset, p.sfo.data(), p.sfo.size())) {
        return Fail(PackageResult::kReadFailed, "cannot read param.sfo");
    }
    return {};
}

PackageResult Package::LoadFiles() {
    Impl& p = *impl_;
    const Entry* keys = p.Find(kEntryKeys);
    const Entry* image_key = p.Find(kImageKey);
    if (!keys || !image_key || keys->size < 32 + 7 * 32 + 4 * 256 || image_key->size < 256) {
        return Fail(PackageResult::kUnsupported, "package has no key entries");
    }
    const uint32_t key_index = (image_key->flags2 >> 12) & 0xF;
    if (key_index != kFakeImageKeyIndex) {
        return Fail(PackageResult::kUnsupported, "image key index " + std::to_string(key_index) + ", not a fake package");
    }

    // ENTRY_KEYS: a seed digest, 7 digests and 7 RSA-encrypted keys, of which the fourth is dk3.
    uint8_t key3[256];
    if (!p.ReadAt(keys->offset + 32 + 7 * 32 + 3 * 256, key3, sizeof(key3)) ||
        !RsaDecrypt(kPkgDerivedKey3Keyset, key3, p.dk3)) {
        return Fail(PackageResult::kUnsupported, "cannot decrypt dk3");
    }
    uint8_t image_key_data[256], ivkey[32];
    if (!p.ReadAt(image_key->offset, image_key_data, sizeof(image_key_data)) || !p.IvKey(*image_key, ivkey) ||
        !DecryptWithIvKey(ivkey, image_key_data, sizeof(image_key_data)) ||
        !RsaDecrypt(kFakeKeyset, image_key_data, p.ekpfs)) {
        return Fail(PackageResult::kUnsupported, "cannot decrypt the image key");
    }

    // PfsGenCryptoKey: HMAC-SHA256(ekpfs, 1 || seed) is the tweak key, then the data key.
    uint8_t input[20], digest[32];
    const uint32_t index = 1;
    std::memcpy(input, &index, sizeof(index));
    if (!p.ReadAt(p.pfs_offset + 0x370, input + 4, 16)) {
        return Fail(PackageResult::kReadFailed, "cannot read the PFS seed");
    }
    if (!crypto::HmacSha256(p.ekpfs.data(), p.ekpfs.size(), input, sizeof(input), digest) ||
        !p.tweak_key.Init(AesMode::kEcb, digest) || !p.data_key.Init(AesMode::kEcb, digest + 16)) {
        return Fail(PackageResult::kUnsupported, "cannot create the PFS keys");
    }

    // GetPFSCOffset: the compressed image starts on a 0x10000 boundary after the outer header.
    const uint64_t limit = std::min(p.pfs_size, p.pfs_cache_size * 2);
    for (uint64_t at = 0x20000; at + 4 <= limit && !p.pfsc_offset; at += 0x10000) {
        const uint8_t* magic = p.ReadPfs(at, 4);
        if (!magic) {
            return Fail(PackageResult::kReadFailed, "cannot read the PFS image");
        }
        if (uint32_t value; std::memcpy(&value, magic, 4), value == kPfscMagic) {
            p.pfsc_offset = at;
        }
    }
    if (!p.pfsc_offset) {
        return Fail(PackageResult::kUnsupported, "no PFSC image (wrong keys?)");
    }
    PfscHeader pfsc;
    const uint8_t* pfsc_data = p.ReadPfs(p.pfsc_offset, sizeof(pfsc));
    if (!pfsc_data) {
        return Fail(PackageResult::kReadFailed, "cannot read the PFSC header");
    }
    std::memcpy(&pfsc, pfsc_data, sizeof(pfsc));
    if (pfsc.block_sz2 != int64_t(kBlockSize) || pfsc.data_length <= 0 || pfsc.block_offsets < 0) {
        return Fail(PackageResult::kUnsupported, "unexpected PFSC header");
    }
    p.num_blocks = uint64_t(pfsc.data_length) / kBlockSize;
    const uint8_t* map = p.ReadPfs(p.pfsc_offset + uint64_t(pfsc.block_offsets), (p.num_blocks + 1) * 8);
    if (!map) {
        return Fail(PackageResult::kReadFailed, "cannot read the PFSC block map");
    }
    p.sector_map.resize(p.num_blocks + 1);
    std::memcpy(p.sector_map.data(), map, p.sector_map.size() * 8);

    // The inner PFS: its header, the 0xA8-byte inodes that follow, then the directories from the super-root.
    Bytes block;
    if (!p.ReadBlocks(0, 1, block)) {
        return Fail(PackageResult::kReadFailed, "cannot read the PFS header");
    }
    PfsHeader header;
    std::memcpy(&header, block.data(), sizeof(header));
    if (header.block_size != int32_t(kBlockSize) || (header.mode & (kPfsSigned | kPfsIs64Bit)) ||
        header.dinode_count <= 0 || header.dinode_block_count <= 0 || header.superroot_ino < 0) {
        return Fail(PackageResult::kUnsupported, "unexpected PFS header");
    }
    if (!p.ReadBlocks(1, uint64_t(header.dinode_block_count), block)) {
        return Fail(PackageResult::kReadFailed, "cannot read the inodes");
    }
    for (size_t at = 0; at < block.size(); at += kBlockSize) {
        for (size_t offset = 0; offset + kInodeSize <= kBlockSize; offset += kInodeSize) {
            Inode node;
            std::memcpy(&node, &block[at + offset], sizeof(node));
            if (node.mode == 0) {
                break;
            }
            p.inodes.push_back(node);
        }
    }
    if (p.inodes.size() < uint64_t(header.dinode_count)) {
        return Fail(PackageResult::kReadFailed, "read " + std::to_string(p.inodes.size()) + " of " +
                                                    std::to_string(header.dinode_count) + " inodes");
    }

    std::vector<Item> root;
    if (!p.ReadDir(uint32_t(header.superroot_ino), root)) {
        return Fail(PackageResult::kReadFailed, "cannot read the super-root");
    }
    const auto uroot = std::find_if(root.begin(), root.end(), [](const Item& item) { return item.path == "uroot"; });
    if (uroot == root.end()) {
        return Fail(PackageResult::kReadFailed, "no uroot in the PFS");
    }
    std::vector<bool> visited(p.inodes.size());
    std::vector<std::pair<std::string, uint32_t>> pending{{std::string(), uroot->inode}};
    while (!pending.empty()) {
        const auto [prefix, ino] = pending.back();
        pending.pop_back();
        if (ino >= visited.size() || visited[ino]) {
            return Fail(PackageResult::kReadFailed, "PFS directory loop");
        }
        visited[ino] = true;
        std::vector<Item> children;
        if (!p.ReadDir(ino, children)) {
            return Fail(PackageResult::kReadFailed, "cannot read the directory " + prefix);
        }
        for (Item& child : children) {
            if (child.type != kPfsFile && child.type != kPfsDir) {
                continue;
            }
            if (!IsSafeName(child.path) || child.inode >= p.inodes.size()) {
                return Fail(PackageResult::kReadFailed, "invalid PFS entry in " + prefix);
            }
            child.path = prefix.empty() ? child.path : prefix + "/" + child.path;
            if (child.type == kPfsDir) {
                pending.emplace_back(child.path, child.inode);
            } else {
                const Inode& node = p.inodes[child.inode];
                if (node.flags & kInodeCompressed) {
                    return Fail(PackageResult::kUnsupported, child.path + " is PFS-compressed");
                }
                if (node.size < 0 || uint64_t(node.blocks) * kBlockSize < uint64_t(node.size) ||
                    uint64_t(node.loc) + node.blocks > p.num_blocks) {
                    return Fail(PackageResult::kReadFailed, child.path + " lies outside the PFS");
                }
                p.total += uint64_t(node.size);
                ++p.files;
            }
            p.items.push_back(std::move(child));
        }
    }
    std::sort(p.items.begin(), p.items.end(), [](const Item& a, const Item& b) { return a.path < b.path; });
    return {};
}

PackageResult Package::Extract(const fs::path& out, const std::function<bool(uint64_t, uint64_t)>& progress,
                               const std::function<void(const std::string&)>& file_started, const ExtractOptions& options) {
    Impl& p = *impl_;
    if (!options.skip_metadata) {
        // The metadata entries go to sce_sys first, as shadPS4 writes them; the file system's own copies replace them.
        for (const Entry& entry : p.entries) {
            if (entry.id < kFirstMetadataEntry) {
                continue;
            }
            Bytes data(entry.size);
            if (!p.ReadAt(entry.offset, data.data(), data.size())) {
                return Fail(PackageResult::kReadFailed, "cannot read entry " + std::to_string(entry.id));
            }
            uint8_t ivkey[32];
            if ((entry.flags1 & kEntryEncrypted) &&
                (!p.IvKey(entry, ivkey) || !DecryptWithIvKey(ivkey, data.data(), data.size()))) {
                return Fail(PackageResult::kUnsupported, "cannot decrypt entry " + std::to_string(entry.id));
            }
            const fs::path target = out / "sce_sys" / PathFromUtf8(EntryName(entry.id));
            if (!WriteWholeFile(target, data.data(), data.size())) {
                return Fail(PackageResult::kWriteFailed, "cannot write " + Utf8(target));
            }
        }
    }

#ifdef POSIX_FADV_SEQUENTIAL
    if (p.fd >= 0) {
        posix_fadvise(p.fd, 0, 0, POSIX_FADV_SEQUENTIAL);
    }
#endif
    return p.RunExtract(out, progress, file_started, options);
}

} // namespace dcp
