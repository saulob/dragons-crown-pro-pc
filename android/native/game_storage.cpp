// SPDX-License-Identifier: GPL-2.0-or-later
#include "game_storage.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/vfs.h>
#endif
#endif

#include "crypto.h"
#include "game_install.h"
#include "install_lock.h"
#include "utf8.h"

namespace dcp::android::storage {
namespace {

constexpr size_t kCopyBuffer = 1u << 20;
constexpr size_t kMaxSmallFile = 64u << 10;

std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string Trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return std::string(text);
}

std::vector<std::string_view> Split(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    for (size_t at = 0;;) {
        const size_t end = text.find(separator, at);
        parts.push_back(text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
        if (end == std::string_view::npos) break;
        at = end + 1;
    }
    return parts;
}

std::map<std::string, std::string> KeyValues(std::string_view text) {
    std::map<std::string, std::string> values;
    for (std::string_view line : Split(text, '\n')) {
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        values[Trim(line.substr(0, equals))] = Trim(line.substr(equals + 1));
    }
    return values;
}

bool ReadSmall(const fs::path& path, std::string& out) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(path, ec))) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return out.size() <= kMaxSmallFile;
}

std::string ErrnoText(int error) {
    switch (error) {
    case ENOSPC: return "the storage is full (ENOSPC)";
    case EFBIG: return "the file is too large for this storage's file system (EFBIG)";
    case EIO: return "an input/output error, the storage may have been removed (EIO)";
    case EROFS: return "the storage is read-only (EROFS)";
#ifdef ENODEV
    case ENODEV: return "the storage is not available (ENODEV)";
#endif
    case EACCES: return "access was refused (EACCES)";
    case ENOENT: return "a folder disappeared, the storage may have been removed (ENOENT)";
    default: return std::strerror(error);
    }
}

// Test seam (Fault): the next write or sync on this thread fails with this errno, through the same error path.
thread_local int t_fail_write = 0;
thread_local int t_fail_sync = 0;

size_t WriteBytes(const void* data, size_t size, std::FILE* file) {
    if (t_fail_write != 0) {
        errno = std::exchange(t_fail_write, 0);
        return 0;
    }
    return std::fwrite(data, 1, size, file);
}

std::string ErrorText(const std::error_code& error) {
#ifdef _WIN32
    if (error.category() != std::generic_category()) return error.message();
#endif
    return ErrnoText(error.value());
}

bool SyncFile(std::FILE* file) {
    if (std::fflush(file) != 0) return false;
    if (t_fail_sync != 0) {
        errno = std::exchange(t_fail_sync, 0);
        return false;
    }
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return fsync(fileno(file)) == 0;
#endif
}

void SyncDirectory([[maybe_unused]] const fs::path& dir) {
#ifndef _WIN32
    const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd >= 0) {
        fsync(fd);
        close(fd);
    }
#endif
}

std::FILE* OpenFile(const fs::path& path, const char* mode) {
#ifdef _WIN32
    const std::wstring wide_mode(mode, mode + std::strlen(mode));
    return _wfopen(path.c_str(), wide_mode.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

bool AtomicWrite(const fs::path& path, const std::string& text, std::string& error, std::error_code* code = nullptr) {
    const fs::path temp = path.parent_path() / (Utf8(path.filename()) + ".tmp");
    std::FILE* file = OpenFile(temp, "wb");
    if (!file) {
        if (code) *code = std::error_code(errno, std::generic_category());
        error = "cannot write " + Utf8(path.filename()) + ": " + ErrnoText(errno);
        return false;
    }
    const bool written = WriteBytes(text.data(), text.size(), file) == text.size() && SyncFile(file);
    const int saved = errno;
    std::fclose(file);
    std::error_code ec;
    if (!written) {
        fs::remove(temp, ec);
        if (code) *code = std::error_code(saved, std::generic_category());
        error = "cannot write " + Utf8(path.filename()) + ": " + ErrnoText(saved);
        return false;
    }
    fs::rename(temp, path, ec);
    if (ec) {
        if (code) *code = ec;
        error = "cannot replace " + Utf8(path.filename()) + ": " + ec.message();
        fs::remove(temp, ec);
        return false;
    }
    SyncDirectory(path.parent_path());
    return true;
}

bool HexId(std::string_view id, size_t size) {
    return id.size() == size && std::all_of(id.begin(), id.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

std::string RootName(std::string_view storage_id) {
    return std::string(kRootPrefix) + std::string(storage_id.substr(0, 12));
}

VolumeKind KindOf(std::string_view key) {
    if (key == "sd") return VolumeKind::kSdCard;
    if (key == "usb") return VolumeKind::kUsb;
    if (key == "other") return VolumeKind::kOther;
    return VolumeKind::kInternal;
}

uint64_t Number(std::string_view text) {
    uint64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9' || value > (UINT64_MAX - 9) / 10) return 0;
        value = value * 10 + uint64_t(c - '0');
    }
    return value;
}

bool SamePath(const fs::path& a, const fs::path& b) {
    return a.lexically_normal() == b.lexically_normal();
}

bool PlainName(const fs::path& name) {
    const std::string text = Utf8(name);
    return !text.empty() && text != "." && text != ".." && text.find('/') == std::string::npos &&
           text.find('\\') == std::string::npos;
}

// The root an external record or a moved internal installation may use: a direct child named game-<12 hex>.
bool ManagedRootName(const fs::path& root, std::string_view storage_id) {
    return ValidStorageId(storage_id) && Utf8(root.filename()) == RootName(storage_id);
}

struct Marker {
    std::string storage_id, volume, transaction;
};

std::optional<Marker> ReadMarker(const fs::path& root) {
    std::string text;
    if (!ReadSmall(root / kMarkerFile, text)) return std::nullopt;
    auto values = KeyValues(text);
    Marker marker{values["storage_id"], values["volume"], values["transaction"]};
    if (!ValidStorageId(marker.storage_id)) return std::nullopt;
    return marker;
}

std::optional<std::string> MarkerId(const fs::path& root) {
    const std::optional<Marker> marker = ReadMarker(root);
    return marker ? std::optional<std::string>(marker->storage_id) : std::nullopt;
}

bool WriteMarker(const fs::path& root, const Record& record, std::string& error, std::string_view transaction = {}) {
    std::string text = "storage_id=" + record.storage_id + "\nvolume=" + record.volume + "\n";
    if (!transaction.empty()) text += "transaction=" + std::string(transaction) + "\n";
    return AtomicWrite(root / kMarkerFile, text, error);
}

bool IsRealDirectory(const fs::path& path) {
    std::error_code ec;
    return fs::is_directory(fs::symlink_status(path, ec));
}

bool RemoveTree(const fs::path& path, std::string& error) {
    std::error_code ec;
    const fs::file_status status = fs::symlink_status(path, ec);
    if (ec || !fs::exists(status)) return true;
    if (fs::is_directory(status)) {
        std::vector<fs::path> children;
        for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) children.push_back(it->path());
        if (ec) {
            error = "cannot list a folder to remove: " + ec.message();
            return false;
        }
        for (const fs::path& child : children) {
            if (!RemoveTree(child, error)) return false;
        }
    }
    fs::remove(path, ec);
    if (ec) {
        error = "cannot remove " + Utf8(path.filename()) + ": " + ec.message();
        return false;
    }
    return true;
}

// The proof a removal needs: the marker names this installation on this volume.
bool Owns(const fs::path& root, const Record& record) {
    const std::optional<Marker> marker = ReadMarker(root);
    return marker && marker->storage_id == record.storage_id && marker->volume == record.volume;
}

// Removes the game-<id> folder of `record` in `home`, never any other folder that merely looks like one.
bool RemoveOwnedRoot(const fs::path& home, const Record& record, std::string& error) {
    if (!ValidStorageId(record.storage_id)) return true;
    const fs::path root = home / RootName(record.storage_id);
    if (!IsRealDirectory(root)) return true;
    if (!Owns(root, record)) {
        error = "the folder is not the recorded installation";
        return false;
    }
    return RemoveManagedChild(home, root, kRootPrefix, error);
}

bool InternalHasBuild(const fs::path& game_dir) {
    return !InstalledBuilds({game_dir / "prepared", game_dir / "image"}).empty();
}

// --- move transaction ---

struct Journal {
    std::string id, state;
    Record from, to;
};

std::string FormatJournal(const Journal& journal) {
    const auto side = [](const char* prefix, const Record& record) {
        return std::string(prefix) + "volume=" + record.volume + "\n" + prefix + "kind=" + KindKey(record.kind) + "\n" +
               prefix + "root=" + Utf8(record.root) + "\n" + prefix + "storage_id=" + record.storage_id + "\n";
    };
    return "format=1\nid=" + journal.id + "\nstate=" + journal.state + "\n" + side("from_", journal.from) +
           side("to_", journal.to);
}

std::optional<Journal> ReadJournal(const fs::path& game_dir) {
    std::string text;
    if (!ReadSmall(game_dir / kMoveJournal, text)) return std::nullopt;
    const auto values = KeyValues(text);
    const auto get = [&](const char* key) {
        const auto found = values.find(key);
        return found == values.end() ? std::string() : found->second;
    };
    Journal journal;
    journal.id = get("id");
    journal.state = get("state");
    const auto side = [&](const std::string& prefix, Record& record) {
        record.volume = get((prefix + "volume").c_str());
        record.kind = KindOf(get((prefix + "kind").c_str()));
        record.root = PathFromUtf8(get((prefix + "root").c_str()));
        record.storage_id = get((prefix + "storage_id").c_str());
    };
    side("from_", journal.from);
    side("to_", journal.to);
    if (get("format") != "1" || !ValidStorageId(journal.id) || journal.from.volume.empty() || journal.to.volume.empty() ||
        (journal.state != "copying" && journal.state != "verified" && journal.state != "activated") ||
        !ValidStorageId(journal.to.storage_id)) {
        return std::nullopt;
    }
    return journal;
}

// The folder a volume's game storage lives in: game_dir for internal storage, the app folder elsewhere.
std::optional<fs::path> HomeOf(const fs::path& game_dir, const std::vector<Volume>& volumes, std::string_view id) {
    if (id == kInternalId) return game_dir;
    if (const Volume* volume = FindVolume(volumes, id)) return volume->app_dir;
    return std::nullopt;
}

fs::path StagingOf(const fs::path& home, std::string_view id) {
    return home / (std::string(kStagingPrefix) + std::string(id));
}

// A move's root: a moved installation always gets its own game-<id> folder, internal storage included.
fs::path MovedRoot(const fs::path& home, const Record& record) {
    return home / RootName(record.storage_id);
}

struct Entry {
    fs::path relative;
    uint64_t size = 0;
    bool directory = false;
    std::string inode; // "" when the system cannot tell
};

std::string InodeKey([[maybe_unused]] const fs::path& path) {
#ifndef _WIN32
    struct stat info {};
    if (lstat(path.c_str(), &info) == 0 && info.st_nlink > 1) {
        return std::to_string(uint64_t(info.st_dev)) + ":" + std::to_string(uint64_t(info.st_ino));
    }
#endif
    return {};
}

bool StagingName(const fs::path& name) {
    return Utf8(name).starts_with(".install-");
}

// prepared/ and image/ of an installation, without the installer's own staging; a link inside means it is not ours.
bool ListInstallation(const fs::path& root, std::vector<Entry>& out, std::string& error) {
    for (const char* top : {"prepared", "image"}) {
        const fs::path base = root / top;
        if (!IsRealDirectory(base)) continue;
        out.push_back({fs::path(top), 0, true, {}});
        std::error_code ec;
        fs::recursive_directory_iterator it(base, fs::directory_options::none, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            const fs::path relative = fs::path(top) / it->path().lexically_relative(base);
            if (it.depth() == 0 && StagingName(it->path().filename())) {
                it.disable_recursion_pending();
                continue;
            }
            const fs::file_status status = it->symlink_status(ec);
            if (ec) break;
            if (fs::is_symlink(status)) {
                error = "the installation holds a link (" + Utf8(relative) + ")";
                return false;
            }
            if (fs::is_directory(status)) {
                out.push_back({relative, 0, true, {}});
            } else if (fs::is_regular_file(status)) {
                const uint64_t size = it->file_size(ec);
                if (ec) break;
                out.push_back({relative, size, false, InodeKey(it->path())});
            }
        }
        if (ec) {
            error = "cannot list the installation: " + ec.message();
            return false;
        }
    }
    return true;
}

using Digest = std::array<uint8_t, 32>;

// Copies `from` to `to` hashing the source as it is read; the copy is synced before it counts.
bool CopyHashed(const fs::path& from, const fs::path& to, uint64_t size, Digest& digest, std::vector<uint8_t>& buffer,
                const std::function<bool(uint64_t)>& advance, bool& cancelled, std::string& error, int& code) {
    std::FILE* in = OpenFile(from, "rb");
    if (!in) {
        code = errno;
        error = "cannot read " + Utf8(from.filename()) + ": " + ErrnoText(code);
        return false;
    }
    std::FILE* out = OpenFile(to, "wb");
    if (!out) {
        code = errno;
        error = "cannot create " + Utf8(to.filename()) + ": " + ErrnoText(code);
        std::fclose(in);
        return false;
    }
    crypto::Sha256Stream hash;
    uint64_t copied = 0;
    bool ok = true;
    while (ok) {
        const size_t read = std::fread(buffer.data(), 1, buffer.size(), in);
        if (read == 0) {
            if (std::ferror(in)) {
                code = errno;
                error = "cannot read " + Utf8(from.filename()) + ": " + ErrnoText(code);
                ok = false;
            }
            break;
        }
        hash.Update(buffer.data(), read);
        if (WriteBytes(buffer.data(), read, out) != read) {
            code = errno;
            error = "cannot write " + Utf8(to.filename()) + ": " + ErrnoText(code);
            ok = false;
            break;
        }
        copied += read;
        if (!advance(read)) {
            cancelled = true;
            ok = false;
        }
    }
    if (ok && !SyncFile(out)) {
        code = errno;
        error = "cannot sync " + Utf8(to.filename()) + ": " + ErrnoText(code);
        ok = false;
    }
    if (std::fclose(out) != 0 && ok) {
        code = errno;
        error = "cannot close " + Utf8(to.filename()) + ": " + ErrnoText(code);
        ok = false;
    }
    std::fclose(in);
    if (ok && copied != size) {
        error = Utf8(from.filename()) + " changed size while it was copied";
        ok = false;
    }
    uint8_t value[32];
    if (ok && !hash.Finish(value)) {
        error = "SHA-256 is not available";
        ok = false;
    }
    if (ok) std::copy(std::begin(value), std::end(value), digest.begin());
    return ok;
}

bool HashFile(const fs::path& path, Digest& digest, std::vector<uint8_t>& buffer,
              const std::function<bool(uint64_t)>& advance, bool& cancelled, std::string& error) {
    std::FILE* in = OpenFile(path, "rb");
    if (!in) {
        error = "cannot read back " + Utf8(path.filename()) + ": " + ErrnoText(errno);
        return false;
    }
    crypto::Sha256Stream hash;
    bool ok = true;
    for (;;) {
        const size_t read = std::fread(buffer.data(), 1, buffer.size(), in);
        if (read == 0) {
            if (std::ferror(in)) {
                error = "cannot read back " + Utf8(path.filename()) + ": " + ErrnoText(errno);
                ok = false;
            }
            break;
        }
        hash.Update(buffer.data(), read);
        if (!advance(read)) {
            cancelled = true;
            ok = false;
            break;
        }
    }
    std::fclose(in);
    uint8_t value[32];
    if (ok && !hash.Finish(value)) {
        error = "SHA-256 is not available";
        ok = false;
    }
    if (ok) std::copy(std::begin(value), std::end(value), digest.begin());
    return ok;
}

// Every build that passes the readiness check at `from` must pass it at `to`.
bool BuildsStillValid(const GameRoots& from, const GameRoots& to, std::span<const GameBuild> builds, std::string& error) {
    for (const InstalledBuild& entry : InstalledBuilds(from, builds)) {
        if (!entry.has_image) continue;
        if (CheckGameFiles(BuildPaths(from, *entry.build), builds, true).state != GameFileState::kValid) continue;
        const GameCheck check = CheckGameFiles(BuildPaths(to, *entry.build), builds, true);
        if (check.state != GameFileState::kValid) {
            error = std::string(entry.build->label) + " does not pass the readiness check after the copy (" +
                    check.detail + ")";
            return false;
        }
    }
    return true;
}

// The old installation, removed only where its identity is proven: internal 2.0.0 folders by fixed name, a game-<id>
// root by its marker.
bool RemoveSource(const fs::path& game_dir, const std::vector<Volume>& volumes, const Record& from, std::string& error) {
    const std::optional<fs::path> home = HomeOf(game_dir, volumes, from.volume);
    if (!home) {
        error = "the old location's storage is not available";
        return false;
    }
    if (from.internal() && from.storage_id.empty()) {
        if (!SamePath(from.root, game_dir)) {
            error = "the old internal location is not the app's game folder";
            return false;
        }
        return RemoveManagedChild(game_dir, game_dir / "prepared", "prepared", error) &&
               RemoveManagedChild(game_dir, game_dir / "image", "image", error);
    }
    return RemoveOwnedRoot(*home, from, error);
}

// The old installation's folder, where its install lock lives; nullopt when it is not there to lock.
std::optional<fs::path> SourceRoot(const fs::path& game_dir, const std::vector<Volume>& volumes, const Record& from) {
    const std::optional<fs::path> home = HomeOf(game_dir, volumes, from.volume);
    if (!home) return std::nullopt;
    const fs::path root = from.internal() && from.storage_id.empty() ? game_dir : MovedRoot(*home, from);
    return IsRealDirectory(root) ? std::optional<fs::path>(root) : std::nullopt;
}

int FaultErrno(Fault fault) {
    switch (fault) {
    case Fault::kNoSpace: return ENOSPC;
    case Fault::kFileTooLarge: return EFBIG;
    case Fault::kIoError: return EIO;
    case Fault::kReadOnly: return EROFS;
    case Fault::kSyncFailed: return EIO;
    case Fault::kNone:
    case Fault::kFail:
    case Fault::kCrash: break;
    }
    return 0;
}

// Arms the errno seam for one step; whatever the step did not consume is disarmed when it ends.
struct ArmedFault {
    explicit ArmedFault(Fault fault) {
        if (fault == Fault::kSyncFailed) {
            t_fail_sync = EIO;
        } else {
            t_fail_write = FaultErrno(fault);
        }
    }
    ~ArmedFault() {
        t_fail_write = 0;
        t_fail_sync = 0;
    }
    ArmedFault(const ArmedFault&) = delete;
    ArmedFault& operator=(const ArmedFault&) = delete;
};

} // namespace

MoveStatus StatusOfError(std::error_code error, const fs::path& home) {
    if (error == std::errc::no_space_on_device) return MoveStatus::kNoSpace;
    if (error == std::errc::file_too_large) return MoveStatus::kFileTooLarge;
    if (error == std::errc::read_only_file_system || error == std::errc::no_such_device) return MoveStatus::kStorageUnavailable;
    if (!home.empty() && !IsRealDirectory(home)) return MoveStatus::kStorageUnavailable;
    return MoveStatus::kFailed;
}

// --- volumes ---

std::vector<Volume> ParseVolumes(std::string_view text) {
    std::vector<Volume> volumes;
    for (std::string_view line : Split(text, '\n')) {
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const std::vector<std::string_view> fields = Split(line, '\t');
        if (fields.size() < 9 || fields[0] != "volume" || fields[1].empty() || fields[7].empty()) continue;
        Volume volume;
        volume.id = fields[1] == kInternalId ? std::string(kInternalId) : Lower(fields[1]);
        volume.kind = KindOf(fields[2]);
        if ((volume.id == kInternalId) != (volume.kind == VolumeKind::kInternal)) continue;
        volume.removable = fields[3] == "1";
        volume.writable = fields[4] == "1";
        volume.total = Number(fields[5]);
        volume.free = Number(fields[6]);
        volume.app_dir = PathFromUtf8(std::string(fields[7]));
        volume.label = std::string(fields[8]);
        if (!volume.app_dir.is_absolute() || FindVolume(volumes, volume.id)) continue;
        volumes.push_back(std::move(volume));
    }
    return volumes;
}

const char* KindKey(VolumeKind kind) {
    switch (kind) {
    case VolumeKind::kSdCard: return "sd";
    case VolumeKind::kUsb: return "usb";
    case VolumeKind::kOther: return "other";
    case VolumeKind::kInternal: break;
    }
    return "internal";
}

const Volume* FindVolume(const std::vector<Volume>& volumes, std::string_view id) {
    for (const Volume& volume : volumes) {
        if (volume.id == id) return &volume;
    }
    return nullptr;
}

std::string VolumeName(VolumeKind kind, const std::string& label) {
    switch (kind) {
    case VolumeKind::kInternal: return "Internal Storage";
    case VolumeKind::kSdCard: return "SD Card";
    case VolumeKind::kUsb: return "USB Storage";
    case VolumeKind::kOther: break;
    }
    return label.empty() ? std::string("Removable Storage") : label;
}

std::string VolumeName(const Volume& volume) { return VolumeName(volume.kind, volume.label); }

std::string LogName(VolumeKind kind, std::string_view id) {
    std::string name = kind == VolumeKind::kInternal ? "<internal-storage>"
                       : kind == VolumeKind::kSdCard ? "<sd-card"
                       : kind == VolumeKind::kUsb    ? "<usb-storage"
                                                     : "<removable-storage";
    if (kind != VolumeKind::kInternal) name += " " + std::string(id.substr(0, 4)) + "...>";
    return name;
}

// --- record ---

std::string NewStorageId() {
    std::random_device device;
    std::string id;
    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 8; ++i) {
        const unsigned value = device();
        for (int shift = 0; shift < 8; shift += 2) {
            const unsigned byte = (value >> (shift * 4)) & 0xffu;
            id += kHex[byte >> 4];
            id += kHex[byte & 15u];
        }
    }
    return id.substr(0, 32);
}

bool ValidStorageId(std::string_view id) { return HexId(id, 32); }

std::string FormatRecord(const Record& record) {
    return "format=1\nvolume=" + record.volume + "\nkind=" + KindKey(record.kind) + "\nlabel=" + record.label +
           "\nroot=" + Utf8(record.root) + "\nstorage_id=" + record.storage_id + "\n";
}

std::optional<Record> ParseRecord(std::string_view text) {
    const auto values = KeyValues(text);
    const auto get = [&](const char* key) {
        const auto found = values.find(key);
        return found == values.end() ? std::string() : found->second;
    };
    if (get("format") != "1") return std::nullopt;
    Record record;
    record.volume = get("volume");
    record.kind = KindOf(get("kind"));
    record.label = get("label");
    record.root = PathFromUtf8(get("root"));
    record.storage_id = get("storage_id");
    if (record.volume.empty() || (record.volume == kInternalId) != (record.kind == VolumeKind::kInternal)) {
        return std::nullopt;
    }
    if (!record.internal() && !ManagedRootName(record.root, record.storage_id)) return std::nullopt;
    if (record.internal() && !record.storage_id.empty() && !ValidStorageId(record.storage_id)) return std::nullopt;
    if (!record.root.empty() && !record.root.is_absolute()) return std::nullopt;
    return record;
}

std::optional<Record> ReadRecord(const fs::path& game_dir, bool* present) {
    std::error_code ec;
    const bool exists = fs::exists(fs::symlink_status(game_dir / kRecordFile, ec));
    if (present) *present = exists;
    std::string text;
    if (!exists || !ReadSmall(game_dir / kRecordFile, text)) return std::nullopt;
    return ParseRecord(text);
}

bool WriteRecord(const fs::path& game_dir, const Record& record, std::string& error) {
    std::error_code ec;
    fs::create_directories(game_dir, ec);
    return AtomicWrite(game_dir / kRecordFile, FormatRecord(record), error);
}

fs::path ExternalRoot(const fs::path& app_dir, std::string_view storage_id) { return app_dir / RootName(storage_id); }

const char* StateName(State state) {
    switch (state) {
    case State::kAvailable: return "available";
    case State::kMissing: return "missing";
    case State::kMismatch: return "different storage";
    case State::kInvalid: return "invalid record";
    }
    return "unknown";
}

Location Resolve(const fs::path& game_dir, const std::vector<Volume>* volumes) {
    Location location;
    location.record.root = game_dir;
    bool present = false;
    const std::optional<Record> record = ReadRecord(game_dir, &present);
    if (!present) {
        location.legacy = true;
        return location;
    }
    if (!record) {
        if (InternalHasBuild(game_dir)) {
            location.reason = "the storage record cannot be read; the installation in internal storage is used";
            return location;
        }
        location.state = State::kInvalid;
        location.reason = "the storage record cannot be read";
        return location;
    }
    location.record = *record;
    if (record->internal()) {
        location.record.root = record->storage_id.empty() ? game_dir : MovedRoot(game_dir, *record);
        if (!record->storage_id.empty()) {
            if (!IsRealDirectory(location.record.root)) {
                location.state = State::kMissing;
                location.reason = "the internal game folder is missing";
            } else if (MarkerId(location.record.root) != record->storage_id) {
                location.state = State::kMismatch;
                location.reason = "the internal game folder has no matching identity";
            }
        }
        return location;
    }
    if (volumes) {
        const Volume* volume = FindVolume(*volumes, record->volume);
        if (!volume) {
            location.state = State::kMissing;
            location.reason = "the volume is not mounted";
            return location;
        }
        location.record.root = ExternalRoot(volume->app_dir, record->storage_id);
        location.record.label = volume->label;
    }
    if (!IsRealDirectory(location.record.root)) {
        location.state = State::kMissing;
        location.reason = "the game folder on the volume is not reachable";
    } else if (MarkerId(location.record.root) != record->storage_id) {
        location.state = State::kMismatch;
        location.reason = "the folder on the volume is not this installation";
    }
    return location;
}

GameRoots RootsFor(const Location& location) {
    return {location.record.root / "prepared", location.record.root / "image"};
}

bool EnsureRecord(const fs::path& game_dir, std::string& error) {
    bool present = false;
    ReadRecord(game_dir, &present);
    if (present || MovePending(game_dir)) return true;
    Record record;
    record.root = game_dir;
    return WriteRecord(game_dir, record, error);
}

// --- install target ---

bool InstallPending(const fs::path& game_dir) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(game_dir / kInstallTargetFile, ec));
}

namespace {

std::optional<Record> ReadTarget(const fs::path& game_dir) {
    std::string text;
    if (!ReadSmall(game_dir / kInstallTargetFile, text)) return std::nullopt;
    return ParseRecord(text);
}

// Where a recorded location's folder is now: its volume may be mounted at another path than when it was recorded.
fs::path CurrentRoot(const fs::path& game_dir, const std::vector<Volume>& volumes, const Record& record) {
    if (record.internal()) return record.storage_id.empty() ? game_dir : MovedRoot(game_dir, record);
    if (const Volume* volume = FindVolume(volumes, record.volume)) return ExternalRoot(volume->app_dir, record.storage_id);
    return record.root;
}

bool VolumeReachable(const fs::path& game_dir, const std::vector<Volume>& volumes, const Record& record) {
    const std::optional<fs::path> home = HomeOf(game_dir, volumes, record.volume);
    return home && IsRealDirectory(*home);
}

GameRoots RootsAt(const fs::path& root) { return {root / "prepared", root / "image"}; }

bool HoldsValidBuild(const fs::path& root, std::span<const GameBuild> builds) {
    for (const InstalledBuild& entry : InstalledBuilds(RootsAt(root), builds)) {
        if (entry.has_image && CheckGameFiles(BuildPaths(RootsAt(root), *entry.build), builds, true).state ==
                                   GameFileState::kValid) {
            return true;
        }
    }
    return false;
}

bool SameInstallation(const Record& a, const Record& b) {
    return a.volume == b.volume && a.storage_id == b.storage_id;
}

// The owned folder of `record`, removed only when nothing is installed in it.
bool RemoveIfEmpty(const fs::path& home, const Record& record, std::span<const GameBuild> builds, std::string& error) {
    if (!InstalledBuilds(RootsAt(home / RootName(record.storage_id)), builds).empty()) return false;
    return RemoveOwnedRoot(home, record, error);
}

} // namespace

std::optional<InstallTarget> BeginInstall(const fs::path& game_dir, const std::vector<Volume>& volumes,
                                          const Volume& volume, std::string& error, std::span<const GameBuild> builds) {
    if (MovePending(game_dir)) {
        error = "a move of the installation is not finished";
        return std::nullopt;
    }
    if (InstallPending(game_dir)) RecoverInstall(game_dir, volumes, {}, builds);
    if (InstallPending(game_dir)) AbortInstall(game_dir, volumes, {}, builds);
    if (InstallPending(game_dir)) {
        error = "an earlier installation is not finished";
        return std::nullopt;
    }
    const Location current = Resolve(game_dir, &volumes);
    if (current.available() && current.record.volume == volume.id) return InstallTarget{current, false};
    if (current.available() && !InstalledBuilds(RootsFor(current), builds).empty()) {
        error = "installed builds stay together: move the installation instead";
        return std::nullopt;
    }
    if (!volume.writable) {
        error = "the storage is read-only";
        return std::nullopt;
    }
    InstallTarget target;
    target.pending = true;
    Record& record = target.location.record;
    record.volume = volume.id;
    record.kind = volume.kind;
    record.label = volume.label;
    if (volume.id == kInternalId) {
        record.root = game_dir;
        std::error_code ec;
        fs::create_directories(game_dir, ec);
        if (!AtomicWrite(game_dir / kInstallTargetFile, FormatRecord(record), error)) return std::nullopt;
        return target;
    }
    if (!IsRealDirectory(volume.app_dir)) {
        error = "the app folder on the storage is not available";
        return std::nullopt;
    }
    record.storage_id = NewStorageId();
    record.root = ExternalRoot(volume.app_dir, record.storage_id);
    // The target is recorded before its folder exists, so a killed process leaves nothing unaccounted for.
    if (!AtomicWrite(game_dir / kInstallTargetFile, FormatRecord(record), error)) return std::nullopt;
    std::error_code ec;
    const bool created = fs::create_directory(record.root, ec);
    if (!created || !WriteMarker(record.root, record, error)) {
        if (!created) error = "cannot create the game folder: " + (ec ? ErrorText(ec) : std::string("it already exists"));
        if (created) fs::remove(record.root, ec);
        fs::remove(game_dir / kInstallTargetFile, ec);
        return std::nullopt;
    }
    SyncDirectory(volume.app_dir);
    return target;
}

bool CommitInstall(const fs::path& game_dir, const std::vector<Volume>& volumes, std::string& error,
                   std::span<const GameBuild> builds) {
    const std::optional<Record> pending = ReadTarget(game_dir);
    if (!pending) {
        if (InstallPending(game_dir)) error = "the installation target cannot be read";
        return !InstallPending(game_dir);
    }
    Record target = *pending;
    target.root = CurrentRoot(game_dir, volumes, target);
    if (!target.internal() && (!IsRealDirectory(target.root) || MarkerId(target.root) != target.storage_id)) {
        error = "the new installation's folder is not reachable";
        return false;
    }
    if (!HoldsValidBuild(target.root, builds)) {
        error = "no installed build passes the readiness check at the new location";
        return false;
    }
    const std::optional<Record> previous = ReadRecord(game_dir);
    if (!WriteRecord(game_dir, target, error)) return false;
    std::error_code ec;
    fs::remove(game_dir / kInstallTargetFile, ec);
    SyncDirectory(game_dir);
    if (!previous || SameInstallation(*previous, target) || previous->storage_id.empty()) return true;
    const fs::path old_root = CurrentRoot(game_dir, volumes, *previous);
    std::string ignored;
    if (VolumeReachable(game_dir, volumes, *previous)) {
        if (!IsRealDirectory(old_root) || !Owns(old_root, *previous)) return true;
        const fs::path home = *HomeOf(game_dir, volumes, previous->volume);
        if (RemoveIfEmpty(home, *previous, builds, ignored) && !IsRealDirectory(old_root)) return true;
    }
    Record retired = *previous;
    retired.root = old_root;
    AddRetired(game_dir, retired, ignored);
    return true;
}

void AbortInstall(const fs::path& game_dir, const std::vector<Volume>& volumes,
                  const std::function<void(const std::string&)>& log, std::span<const GameBuild> builds) {
    if (!InstallPending(game_dir)) return;
    const auto note = [&](const std::string& line) {
        if (log) log("game storage: " + line);
    };
    std::error_code ec;
    const std::optional<Record> pending = ReadTarget(game_dir);
    const std::optional<Record> active = ReadRecord(game_dir);
    if (pending && !pending->internal() && !(active && SameInstallation(*active, *pending))) {
        Record target = *pending;
        target.root = CurrentRoot(game_dir, volumes, target);
        std::string error;
        if (!VolumeReachable(game_dir, volumes, target)) {
            AddRetired(game_dir, target, error);
            note("the unfinished installation's folder is kept until its storage returns");
        } else if (IsRealDirectory(target.root) && Owns(target.root, target) &&
                   (!RemoveIfEmpty(*HomeOf(game_dir, volumes, target.volume), target, builds, error) ||
                    IsRealDirectory(target.root))) {
            AddRetired(game_dir, target, error);
            note("the unfinished installation's folder holds files; it is kept as an old copy");
        }
    }
    fs::remove(game_dir / kInstallTargetFile, ec);
    SyncDirectory(game_dir);
    note("installation target dropped; the active location is unchanged");
}

Recovery RecoverInstall(const fs::path& game_dir, const std::vector<Volume>& volumes,
                        const std::function<void(const std::string&)>& log, std::span<const GameBuild> builds) {
    Recovery recovery;
    if (!InstallPending(game_dir)) return recovery;
    recovery.journal = true;
    const auto note = [&](const std::string& text) {
        recovery.text = text;
        if (log) log("game storage: recovery: " + text);
    };
    const std::optional<Record> pending = ReadTarget(game_dir);
    if (pending && !VolumeReachable(game_dir, volumes, *pending)) {
        recovery.pending = true;
        note("an interrupted installation waits for its storage");
        return recovery;
    }
    if (pending) {
        const fs::path root = CurrentRoot(game_dir, volumes, *pending);
        if (pending->internal() || MarkerId(root) == pending->storage_id) {
            if (!FinishInterruptedInstalls(RootsAt(root), builds)) {
                recovery.pending = true;
                note("an interrupted installation could not be put back yet");
                return recovery;
            }
            std::string error;
            if (HoldsValidBuild(root, builds) && CommitInstall(game_dir, volumes, error, builds)) {
                note("the interrupted installation was complete and is now active");
                return recovery;
            }
        }
    }
    AbortInstall(game_dir, volumes, log, builds);
    note("the interrupted installation was rolled back; the active location is unchanged");
    return recovery;
}

// --- retired copies ---

std::vector<Record> ReadRetired(const fs::path& game_dir) {
    std::vector<Record> records;
    std::string text;
    if (!ReadSmall(game_dir / kRetiredFile, text)) return records;
    for (std::string_view line : Split(text, '\n')) {
        if (!line.starts_with("copy=")) continue;
        const std::vector<std::string_view> fields = Split(line.substr(5), '\t');
        if (fields.size() < 4) continue;
        Record record;
        record.volume = Lower(fields[0]);
        record.kind = KindOf(fields[1]);
        record.storage_id = std::string(fields[2]);
        record.root = PathFromUtf8(std::string(fields[3]));
        if (fields.size() > 4) record.label = std::string(fields[4]);
        if (record.volume.empty() || !ValidStorageId(record.storage_id) ||
            (record.volume == kInternalId) != (record.kind == VolumeKind::kInternal)) {
            continue;
        }
        records.push_back(std::move(record));
    }
    return records;
}

namespace {

std::string CleanField(std::string text) {
    for (char& c : text) {
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    }
    return text;
}

bool WriteRetired(const fs::path& game_dir, const std::vector<Record>& records, std::string& error) {
    std::error_code ec;
    if (records.empty()) {
        fs::remove(game_dir / kRetiredFile, ec);
        return true;
    }
    std::string text = "format=1\n";
    for (const Record& record : records) {
        text += "copy=" + record.volume + "\t" + KindKey(record.kind) + "\t" + record.storage_id + "\t" +
                CleanField(Utf8(record.root)) + "\t" + CleanField(record.label) + "\n";
    }
    return AtomicWrite(game_dir / kRetiredFile, text, error);
}

} // namespace

bool AddRetired(const fs::path& game_dir, const Record& record, std::string& error) {
    if (!ValidStorageId(record.storage_id)) return true;
    std::vector<Record> records = ReadRetired(game_dir);
    for (const Record& known : records) {
        if (SameInstallation(known, record)) return true;
    }
    records.push_back(record);
    return WriteRetired(game_dir, records, error);
}

std::vector<RetiredCopy> RetiredCopies(const fs::path& game_dir, const std::vector<Volume>& volumes, bool prune) {
    std::vector<RetiredCopy> copies;
    const std::vector<Record> records = ReadRetired(game_dir);
    const std::optional<Record> active = ReadRecord(game_dir);
    std::vector<Record> kept;
    for (const Record& record : records) {
        if (active && SameInstallation(*active, record)) continue;
        RetiredCopy copy;
        copy.record = record;
        copy.root = CurrentRoot(game_dir, volumes, record);
        if (VolumeReachable(game_dir, volumes, record)) {
            if (!IsRealDirectory(copy.root) || !Owns(copy.root, record)) continue;
            copy.present = true;
        }
        kept.push_back(record);
        copies.push_back(std::move(copy));
    }
    if (prune && kept.size() != records.size()) {
        std::string ignored;
        WriteRetired(game_dir, kept, ignored);
    }
    return copies;
}

bool RemoveRetired(const fs::path& game_dir, const std::vector<Volume>& volumes, std::string_view storage_id,
                   std::string& error) {
    std::vector<Record> records = ReadRetired(game_dir);
    const auto found = std::find_if(records.begin(), records.end(),
                                    [&](const Record& record) { return record.storage_id == storage_id; });
    if (found == records.end()) {
        error = "the old copy is not listed";
        return false;
    }
    const std::optional<Record> active = ReadRecord(game_dir);
    const std::optional<Record> pending = ReadTarget(game_dir);
    if ((active && SameInstallation(*active, *found)) || (pending && SameInstallation(*pending, *found))) {
        error = "refused to remove the active installation";
        return false;
    }
    if (!VolumeReachable(game_dir, volumes, *found)) {
        error = "the old copy's storage is not available";
        return false;
    }
    const fs::path root = CurrentRoot(game_dir, volumes, *found);
    if (IsRealDirectory(root)) {
        if (!Owns(root, *found)) {
            error = "the folder is not the old copy";
            return false;
        }
        // Released before the removal: Windows cannot delete a folder holding an open lock file.
        if (!FileLock(root / "install.lock").held()) {
            error = "another installation change is running";
            return false;
        }
    }
    if (!RemoveOwnedRoot(*HomeOf(game_dir, volumes, found->volume), *found, error)) return false;
    records.erase(found);
    return WriteRetired(game_dir, records, error);
}

std::string ReadDefault(const fs::path& game_dir) {
    std::string text;
    if (!ReadSmall(game_dir / kDefaultFile, text)) return kAskEveryTime;
    const auto values = KeyValues(text);
    const auto found = values.find("default");
    if (found == values.end() || found->second.empty()) return kAskEveryTime;
    return found->second == kInternalId || found->second == kAskEveryTime ? found->second : Lower(found->second);
}

bool WriteDefault(const fs::path& game_dir, std::string_view value, std::string& error) {
    if (value.empty() || value.find_first_of("\n\r=") != std::string_view::npos) {
        error = "invalid preference";
        return false;
    }
    std::error_code ec;
    fs::create_directories(game_dir, ec);
    return AtomicWrite(game_dir / kDefaultFile, "default=" + std::string(value) + "\n", error);
}

// --- file systems and space ---

FileSystem FileSystemFromMounts(std::string_view mounts, std::string_view volume_id) {
    if (volume_id.empty() || volume_id == kInternalId) return FileSystem::kUnknown;
    const std::string wanted = "/" + Lower(volume_id);
    FileSystem found = FileSystem::kUnknown;
    for (std::string_view line : Split(mounts, '\n')) {
        const std::vector<std::string_view> fields = Split(line, ' ');
        if (fields.size() < 3) continue;
        const std::string point = Lower(fields[1]);
        if (point.size() < wanted.size() || point.compare(point.size() - wanted.size(), wanted.size(), wanted) != 0) {
            continue;
        }
        const std::string type = Lower(fields[2]);
        if (type == "vfat" || type == "msdos" || type == "fat") return FileSystem::kFat;
        if (type == "exfat" || type == "texfat" || type == "ntfs" || type == "ntfs3" || type == "ext4" ||
            type == "f2fs" || type == "btrfs" || type == "xfs") {
            found = FileSystem::kUnlimited;
        }
    }
    return found;
}

FileSystem FileSystemOf([[maybe_unused]] const fs::path& dir, std::string_view volume_id) {
    if (volume_id == kInternalId) return FileSystem::kUnlimited;
#if defined(__linux__) || defined(__ANDROID__)
    struct statfs info {};
    if (statfs(dir.c_str(), &info) == 0) {
        const uint64_t magic = uint64_t(info.f_type) & 0xffffffffu;
        if (magic == 0x4d44) return FileSystem::kFat;
        if (magic == 0x2011BAB0 || magic == 0xEF53 || magic == 0xF2F52010 || magic == 0x5346544E) {
            return FileSystem::kUnlimited;
        }
    }
    std::string mounts;
    std::ifstream in("/proc/self/mounts", std::ios::binary);
    if (in) {
        mounts.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return FileSystemFromMounts(mounts, volume_id);
    }
#endif
    return FileSystem::kUnknown;
}

bool ProbeHardLinks(const fs::path& dir) {
    if (!IsRealDirectory(dir)) return false;
    const std::string id = NewStorageId().substr(0, 12);
    const fs::path file = dir / (".dcp-link-probe-" + id);
    const fs::path link = dir / (".dcp-link-probe-" + id + "-link");
    std::error_code ec;
    {
        std::FILE* out = OpenFile(file, "wb");
        if (!out) return false;
        const bool written = std::fputc('1', out) != EOF;
        std::fclose(out);
        if (!written) {
            fs::remove(file, ec);
            return false;
        }
    }
    fs::create_hard_link(file, link, ec);
    const bool linked = !ec && fs::hard_link_count(file, ec) == 2;
    fs::remove(link, ec);
    fs::remove(file, ec);
    return linked;
}

uint64_t RequiredBytes(const SpaceNeed& need, bool links) {
    uint64_t bytes = need.payload + kInstallMargin;
    if (need.kind == SourceKind::kFolder && !links) bytes += need.payload;
    if (!links) bytes += need.base_bytes; // set for updates only, folder updates included
    return bytes;
}

Destination PlanDestination(const Volume& volume, const SpaceNeed& need, bool links, FileSystem fs_kind) {
    Destination destination;
    destination.volume = &volume;
    destination.links = links;
    destination.required = RequiredBytes(need, links);
    if (volume.free >= destination.required) {
        destination.remaining = volume.free - destination.required;
    } else {
        destination.missing = destination.required - volume.free;
    }
    destination.file_too_large = fs_kind == FileSystem::kFat && need.largest_file > kFat32MaxFile;
    return destination;
}

size_t InitialChoice(const std::vector<Destination>& destinations, std::string_view preference, std::string& reason) {
    reason.clear();
    size_t internal = 0;
    for (size_t i = 0; i < destinations.size(); ++i) {
        if (destinations[i].volume && destinations[i].volume->id == kInternalId) internal = i;
    }
    if (preference != kAskEveryTime) {
        bool listed = false;
        for (size_t i = 0; i < destinations.size(); ++i) {
            if (!destinations[i].volume || destinations[i].volume->id != preference) continue;
            listed = true;
            if (destinations[i].usable()) return i;
            reason = "Your default location, %s, cannot take this installation.";
            reason.replace(reason.find("%s"), 2, VolumeName(*destinations[i].volume));
        }
        if (!listed) reason = "Your default location is not available right now.";
    }
    if (internal < destinations.size() && destinations[internal].usable()) return internal;
    for (size_t i = 0; i < destinations.size(); ++i) {
        if (!destinations[i].usable()) continue;
        if (reason.empty()) {
            reason = "Internal storage does not have enough free space, so %s is selected.";
            reason.replace(reason.find("%s"), 2, VolumeName(*destinations[i].volume));
        }
        return i;
    }
    return internal;
}

InstallSize MeasureInstallation(const fs::path& root) {
    InstallSize size;
    std::vector<Entry> entries;
    std::string error;
    if (!ListInstallation(root, entries, error)) {
        size.ok = false;
        return size;
    }
    std::set<std::string> seen;
    for (const Entry& entry : entries) {
        if (entry.directory) continue;
        ++size.files;
        size.bytes += entry.size;
        size.largest = std::max(size.largest, entry.size);
        if (entry.inode.empty() || seen.insert(entry.inode).second) size.unique += entry.size;
    }
    return size;
}

// --- move ---

const char* MoveStageName(MoveStage stage) {
    switch (stage) {
    case MoveStage::kPreparing: return "Preparing the move";
    case MoveStage::kCopying: return "Copying the game files";
    case MoveStage::kVerifying: return "Verifying the copy";
    case MoveStage::kActivating: return "Activating the new location";
    case MoveStage::kCleaning: return "Removing the old copy";
    }
    return "Moving";
}

bool MovePending(const fs::path& game_dir) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(game_dir / kMoveJournal, ec));
}

bool RemoveManagedChild(const fs::path& parent, const fs::path& child, std::string_view name_prefix, std::string& error) {
    const fs::path normal_parent = parent.lexically_normal();
    const fs::path normal_child = child.lexically_normal();
    std::error_code ec;
    if (parent.empty() || child.empty() || !parent.is_absolute() || !child.is_absolute() ||
        normal_parent == normal_parent.root_path() || std::distance(normal_parent.begin(), normal_parent.end()) < 3 ||
        name_prefix.empty() || !PlainName(normal_child.filename()) ||
        !Utf8(normal_child.filename()).starts_with(name_prefix) || normal_child.parent_path() != normal_parent) {
        error = "refused to remove a folder outside the game storage";
        return false;
    }
    const fs::file_status status = fs::symlink_status(normal_child, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        error = "cannot inspect the folder to remove: " + ec.message();
        return false;
    }
    if (!fs::exists(status)) return true;
    if (fs::is_symlink(status)) {
        error = "refused to remove a link";
        return false;
    }
    const fs::path real_parent = fs::canonical(normal_parent, ec);
    const bool parent_ok = !ec;
    const fs::path real_child = fs::canonical(normal_child, ec);
    if (!parent_ok || ec || real_child.parent_path() != real_parent) {
        error = "refused to remove a folder that resolves outside the game storage";
        return false;
    }
    return RemoveTree(normal_child, error);
}

MoveResult MoveInstallation(const fs::path& game_dir, const std::vector<Volume>& volumes, const Volume& to,
                            const MoveObserver& observer, std::span<const GameBuild> builds) {
    MoveResult result;
    const auto log = [&](const std::string& line) {
        if (observer.log) observer.log("game storage: " + line);
    };
    const auto fault = [&](std::string_view step) { return observer.fault ? observer.fault(step) : Fault::kNone; };
    const auto fail = [&](MoveStatus status, const std::string& detail) {
        result.status = status;
        result.detail = detail;
        log("move failed: " + detail);
        return result;
    };
    if (MovePending(game_dir)) return fail(MoveStatus::kBusy, "an earlier move is not finished");
    const Location from = Resolve(game_dir, &volumes);
    if (!from.available()) return fail(MoveStatus::kStorageUnavailable, "the current location is not available");
    if (from.record.volume == to.id) return fail(MoveStatus::kFailed, "the installation is already there");
    const std::optional<fs::path> home = HomeOf(game_dir, volumes, to.id);
    if (!home || !IsRealDirectory(*home)) return fail(MoveStatus::kStorageUnavailable, "the destination is not available");
    if (!to.writable) return fail(MoveStatus::kStorageUnavailable, "the destination is read-only");

    const fs::path from_root = from.record.root;
    const GameRoots from_roots = RootsFor(from);
    std::optional<FileLock> lock;
    lock.emplace(from_root / "install.lock");
    if (!lock->held()) return fail(MoveStatus::kBusy, "another installation change is running");
    if (!FinishInterruptedInstalls(from_roots, builds)) {
        return fail(MoveStatus::kBusy, "an interrupted installation could not be finished first");
    }
    const auto progress = [&](MoveStage stage, uint64_t done, uint64_t total) {
        return !observer.progress || observer.progress(stage, done, total);
    };
    progress(MoveStage::kPreparing, 0, 0);
    std::vector<Entry> entries;
    std::string error;
    if (!ListInstallation(from_root, entries, error)) return fail(MoveStatus::kFailed, error);
    InstallSize size;
    std::set<std::string> counted;
    for (const Entry& entry : entries) {
        if (entry.directory) continue;
        size.bytes += entry.size;
        size.largest = std::max(size.largest, entry.size);
        if (entry.inode.empty() || counted.insert(entry.inode).second) size.unique += entry.size;
    }
    if (size.bytes == 0) return fail(MoveStatus::kFailed, "there is no installation to move");
    const bool links = ProbeHardLinks(*home);
    const FileSystem fs_kind = FileSystemOf(*home, to.id);
    std::error_code ec;
    const fs::space_info space = fs::space(*home, ec);
    const uint64_t required = (links ? size.unique : size.bytes) + kInstallMargin;
    log("move from " + LogName(from.record.kind, from.record.volume) + " to " + LogName(to.kind, to.id) + ", " +
        std::to_string(size.bytes) + " bytes (" + std::to_string(size.unique) + " unique), required " +
        std::to_string(required) + ", available " + (ec ? std::string("unknown") : std::to_string(space.available)) +
        ", hard links " + (links ? "yes" : "no") + ", file system " +
        (fs_kind == FileSystem::kFat ? "FAT" : fs_kind == FileSystem::kUnlimited ? "large files" : "unknown"));
    if (!ec && space.available < required) {
        return fail(MoveStatus::kNoSpace, std::to_string(required - space.available) + " more bytes are needed");
    }
    if (fs_kind == FileSystem::kFat && size.largest > kFat32MaxFile) {
        return fail(MoveStatus::kFileTooLarge, "a game file is 4 GB or larger and the destination uses FAT32");
    }

    Journal journal;
    journal.id = NewStorageId();
    journal.state = "copying";
    journal.from = from.record;
    journal.to.volume = to.id;
    journal.to.kind = to.kind;
    journal.to.label = to.label;
    journal.to.storage_id = NewStorageId();
    journal.to.root = MovedRoot(*home, journal.to);
    const fs::path staging = StagingOf(*home, journal.id);
    if (fs::exists(fs::symlink_status(journal.to.root, ec))) {
        return fail(MoveStatus::kFailed, "the destination folder already exists");
    }
    std::error_code io;
    const auto write_journal = [&](const char* state) {
        journal.state = state;
        return AtomicWrite(game_dir / kMoveJournal, FormatJournal(journal), error, &io);
    };
    const auto rollback = [&](MoveStatus status, const std::string& detail) {
        std::string cleanup;
        if (!IsRealDirectory(*home)) {
            log("the destination storage is gone; its copy is cleaned up when it returns");
            return fail(status == MoveStatus::kFailed ? MoveStatus::kStorageUnavailable : status, detail);
        }
        const bool removed = RemoveManagedChild(*home, staging, kStagingPrefix, cleanup) &&
                             (!Owns(journal.to.root, journal.to) || RemoveOwnedRoot(*home, journal.to, cleanup));
        if (removed) {
            fs::remove(game_dir / kMoveJournal, ec);
            log("rolled back; the installation stays at its current location");
        } else {
            log("rollback left the copy for the next start: " + cleanup);
        }
        return fail(status, detail);
    };
    const Fault journal_step = fault("journal copying");
    if (journal_step == Fault::kCrash) return result;
    {
        const ArmedFault armed(journal_step);
        if (journal_step == Fault::kFail || !write_journal("copying")) {
            return fail(io ? StatusOfError(io, game_dir) : MoveStatus::kFailed,
                        error.empty() ? std::string("cannot record the move") : error);
        }
    }
    fs::create_directory(staging, ec);
    if (ec) return rollback(MoveStatus::kFailed, "cannot create the copy folder: " + ec.message());
    if (!WriteMarker(staging, journal.to, error, journal.id)) return rollback(MoveStatus::kFailed, error);

    std::vector<uint8_t> buffer(kCopyBuffer);
    std::map<std::string, std::pair<fs::path, Digest>> by_inode;
    std::vector<std::pair<fs::path, Digest>> copied;
    std::vector<std::pair<fs::path, fs::path>> linked;
    const uint64_t copy_total = links ? size.unique : size.bytes;
    uint64_t done = 0;
    bool cancelled = false;
    const auto advance_copy = [&](uint64_t bytes) { return progress(MoveStage::kCopying, done += bytes, copy_total); };
    for (const Entry& entry : entries) {
        const fs::path target = staging / entry.relative;
        if (entry.directory) {
            fs::create_directories(target, ec);
            if (ec) return rollback(MoveStatus::kFailed, "cannot create a folder: " + ErrnoText(ec.value()));
            continue;
        }
        const Fault step = fault("copy " + Utf8(entry.relative));
        if (step == Fault::kCrash) return result;
        if (step == Fault::kFail) return rollback(MoveStatus::kFailed, "cannot write " + Utf8(entry.relative));
        if (links && !entry.inode.empty()) {
            if (const auto found = by_inode.find(entry.inode); found != by_inode.end()) {
                fs::create_hard_link(found->second.first, target, ec);
                if (ec) return rollback(MoveStatus::kFailed, "cannot link a file: " + ec.message());
                linked.emplace_back(found->second.first, target);
                continue;
            }
        }
        Digest digest{};
        int code = 0;
        const ArmedFault armed(step);
        if (!CopyHashed(from_root / entry.relative, target, entry.size, digest, buffer, advance_copy, cancelled, error,
                        code)) {
            return rollback(cancelled ? MoveStatus::kCancelled
                                      : StatusOfError(std::error_code(code, std::generic_category()), *home),
                            cancelled ? std::string("cancelled") : error);
        }
        copied.emplace_back(target, digest);
        if (!entry.inode.empty()) by_inode.emplace(entry.inode, std::make_pair(target, digest));
    }

    uint64_t verified = 0;
    const auto advance_verify = [&](uint64_t bytes) {
        return progress(MoveStage::kVerifying, verified += bytes, copy_total);
    };
    for (const auto& [path, expected] : copied) {
        Digest actual{};
        if (!HashFile(path, actual, buffer, advance_verify, cancelled, error)) {
            return rollback(cancelled ? MoveStatus::kCancelled : MoveStatus::kFailed,
                            cancelled ? std::string("cancelled") : error);
        }
        if (actual != expected) return rollback(MoveStatus::kFailed, "the copy of " + Utf8(path.filename()) + " differs");
    }
    for (const auto& [first, link] : linked) {
        if (!fs::equivalent(first, link, ec)) return rollback(MoveStatus::kFailed, "a linked file differs");
    }
    if (!BuildsStillValid(from_roots, {staging / "prepared", staging / "image"}, builds, error)) {
        return rollback(MoveStatus::kFailed, error);
    }
    const Fault verify_step = fault("verify");
    if (verify_step == Fault::kCrash) return result;
    {
        const ArmedFault armed(verify_step);
        if (verify_step == Fault::kFail || !write_journal("verified")) {
            return rollback(io ? StatusOfError(io, game_dir) : MoveStatus::kFailed,
                            error.empty() ? std::string("cannot record the verified copy") : error);
        }
    }
    log("copy verified: " + std::to_string(copied.size()) + " files hashed, " + std::to_string(linked.size()) + " linked");

    progress(MoveStage::kActivating, 0, 0);
    const Fault rename_step = fault("rename");
    if (rename_step == Fault::kCrash) return result;
    if (rename_step == Fault::kFail) return rollback(MoveStatus::kFailed, "cannot rename the copy");
    if (const int injected = FaultErrno(rename_step)) {
        ec = std::error_code(injected, std::generic_category());
    } else {
        fs::rename(staging, journal.to.root, ec);
    }
    if (ec) return rollback(StatusOfError(ec, *home), "cannot rename the copy: " + ErrorText(ec));
    SyncDirectory(*home);
    if (MarkerId(journal.to.root) != journal.to.storage_id ||
        !BuildsStillValid(from_roots, {journal.to.root / "prepared", journal.to.root / "image"}, builds, error)) {
        return rollback(MoveStatus::kFailed, error.empty() ? std::string("the new location did not validate") : error);
    }
    const Fault record_step = fault("record");
    if (record_step == Fault::kCrash) return result;
    // The volume is checked again right before activation: a card swapped since the copy is never recorded.
    if (!IsRealDirectory(*home) || MarkerId(journal.to.root) != journal.to.storage_id) {
        return rollback(MoveStatus::kStorageUnavailable, "the destination changed before activation");
    }
    {
        const ArmedFault armed(record_step);
        io.clear();
        fs::create_directories(game_dir, ec);
        if (record_step == Fault::kFail || !AtomicWrite(game_dir / kRecordFile, FormatRecord(journal.to), error, &io)) {
            return rollback(io ? StatusOfError(io, game_dir) : MoveStatus::kFailed,
                            error.empty() ? std::string("cannot save the new location") : error);
        }
    }
    log("activated " + LogName(to.kind, to.id));
    result.bytes = size.bytes;
    // The lock file lives in the old root, which the cleanup removes.
    lock.reset();
    const Fault activated_step = fault("journal activated");
    if (activated_step == Fault::kCrash) return result;
    const ArmedFault armed_activated(activated_step);
    if (activated_step == Fault::kFail || !write_journal("activated")) {
        result.status = MoveStatus::kCleanupPending;
        result.detail = "the old copy is removed at the next start";
        log("move done; cleanup pending");
        return result;
    }

    progress(MoveStage::kCleaning, 0, 0);
    const Fault cleanup_step = fault("cleanup");
    if (cleanup_step == Fault::kCrash) return result;
    if (cleanup_step == Fault::kFail || !RemoveSource(game_dir, volumes, from.record, error)) {
        result.status = MoveStatus::kCleanupPending;
        result.detail = error.empty() ? std::string("the old copy is removed at the next start") : error;
        log("move done; cleanup pending: " + result.detail);
        return result;
    }
    fs::remove(game_dir / kMoveJournal, ec);
    result.status = MoveStatus::kMoved;
    log("move done; old copy removed");
    return result;
}

namespace {

// Copy folders of moves that no journal names any more. Without a journal, only the marker written into the copy (same
// volume, same move) proves a folder is ours; an empty one holds nothing to lose.
void SweepStaging(const fs::path& game_dir, const std::vector<Volume>& volumes,
                  const std::function<void(const std::string&)>& note) {
    std::vector<std::pair<std::string, fs::path>> homes = {{kInternalId, game_dir}};
    for (const Volume& volume : volumes) {
        if (volume.id != kInternalId) homes.emplace_back(volume.id, volume.app_dir);
    }
    for (const auto& [id, home] : homes) {
        if (!IsRealDirectory(home)) continue;
        std::error_code ec;
        std::vector<fs::path> stale;
        for (fs::directory_iterator it(home, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string name = Utf8(it->path().filename());
            if (name.starts_with(kStagingPrefix) && ValidStorageId(name.substr(std::strlen(kStagingPrefix))) &&
                IsRealDirectory(it->path())) {
                stale.push_back(it->path());
            }
        }
        for (const fs::path& path : stale) {
            const std::optional<Marker> marker = ReadMarker(path);
            std::string error;
            if (marker && marker->volume == id &&
                marker->transaction == Utf8(path.filename()).substr(std::strlen(kStagingPrefix))) {
                note(RemoveManagedChild(home, path, kStagingPrefix, error) ? "removed an abandoned move copy"
                                                                            : "an abandoned move copy stays: " + error);
            } else if (!fs::remove(path, ec)) {
                note("a folder without the app's marker is left alone");
            }
        }
    }
}

} // namespace

Location Refresh(const fs::path& game_dir, const std::vector<Volume>& volumes,
                 const std::function<void(const std::string&)>& log, std::span<const GameBuild> builds) {
    const auto note = [&](const std::string& line) {
        if (log) log("game storage: " + line);
    };
    for (const Volume& volume : volumes) {
        note("volume " + LogName(volume.kind, volume.id) + (volume.removable ? " removable" : "") +
             (volume.writable ? "" : " read-only") + ", " + std::to_string(volume.free >> 20) + " MiB free of " +
             std::to_string(volume.total >> 20) + " MiB");
    }
    if (!volumes.empty()) {
        RecoverMove(game_dir, volumes, log, builds);
        RecoverInstall(game_dir, volumes, log, builds);
        if (!MovePending(game_dir)) SweepStaging(game_dir, volumes, note);
        for (const RetiredCopy& copy : RetiredCopies(game_dir, volumes)) {
            note("old copy on " + LogName(copy.record.kind, copy.record.volume) +
                 (copy.present ? ", present" : ", its storage is absent"));
        }
    }
    std::string error;
    if (!EnsureRecord(game_dir, error)) note("the 2.0.0 installation could not be registered: " + error);
    Location location = Resolve(game_dir, volumes.empty() ? nullptr : &volumes);
    if (location.available() && !location.record.internal()) {
        const std::optional<Record> stored = ReadRecord(game_dir);
        if (stored && !SamePath(stored->root, location.record.root) && !WriteRecord(game_dir, location.record, error)) {
            note("the volume's new folder could not be recorded: " + error);
        }
    }
    if (location.available() &&
        !RemoveManagedChild(location.record.root, location.record.root / kSourceCopy, kSourceCopy, error)) {
        note("the installer's folder copy could not be removed: " + error);
    }
    note("location " + LogName(location.record.kind, location.record.volume) + ", " + StateName(location.state) +
         (location.reason.empty() ? std::string() : " (" + location.reason + ")") +
         (MovePending(game_dir) ? ", move pending" : "") + (InstallPending(game_dir) ? ", install pending" : ""));
    return location;
}

Recovery RecoverMove(const fs::path& game_dir, const std::vector<Volume>& volumes,
                     const std::function<void(const std::string&)>& log, std::span<const GameBuild> builds) {
    Recovery recovery;
    if (!MovePending(game_dir)) return recovery;
    recovery.journal = true;
    const auto note = [&](const std::string& text) {
        recovery.text = text;
        if (log) log("game storage: recovery: " + text);
    };
    const std::optional<Journal> journal = ReadJournal(game_dir);
    std::error_code ec;
    if (!journal) {
        recovery.pending = true;
        note("the move record cannot be read; nothing is removed");
        return recovery;
    }
    std::string error;
    const std::optional<Record> current = ReadRecord(game_dir);
    const bool activated = journal->state == "activated" ||
                           (current && current->volume == journal->to.volume &&
                            current->storage_id == journal->to.storage_id);
    // An installer writing into the old copy holds its lock: nothing there is removed or activated over it.
    const auto source_busy = [&] {
        const std::optional<fs::path> root = SourceRoot(game_dir, volumes, journal->from);
        return root && !FileLock(*root / "install.lock").held();
    };
    if (activated) {
        if (source_busy()) {
            recovery.pending = true;
            note("an installation change is running in the old copy; its cleanup waits");
            return recovery;
        }
        if (RemoveSource(game_dir, volumes, journal->from, error)) {
            fs::remove(game_dir / kMoveJournal, ec);
            note("the old copy was removed");
        } else {
            recovery.pending = true;
            note("cleanup of the old copy is still pending (" + error + ")");
        }
        return recovery;
    }
    const std::optional<fs::path> home = HomeOf(game_dir, volumes, journal->to.volume);
    if (!home || !IsRealDirectory(*home)) {
        recovery.pending = true;
        note("the destination is not available; the copy is cleaned up when it returns");
        return recovery;
    }
    const fs::path staging = StagingOf(*home, journal->id);
    const fs::path root = MovedRoot(*home, journal->to);
    if (journal->state == "verified") {
        const fs::path copy = IsRealDirectory(root) ? root : staging;
        const Location source = Resolve(game_dir, &volumes);
        const bool source_ok = source.available() && source.record.volume == journal->from.volume;
        std::optional<FileLock> lock;
        if (const std::optional<fs::path> source_root = SourceRoot(game_dir, volumes, journal->from)) {
            lock.emplace(*source_root / "install.lock");
            if (!lock->held()) {
                recovery.pending = true;
                note("an installation change is running in the old copy; the move waits");
                return recovery;
            }
        }
        if (MarkerId(copy) == journal->to.storage_id && source_ok &&
            BuildsStillValid(RootsFor(source), {copy / "prepared", copy / "image"}, builds, error)) {
            if (copy == staging) fs::rename(staging, root, ec);
            if (!ec && MarkerId(root) == journal->to.storage_id && WriteRecord(game_dir, journal->to, error)) {
                Journal done = *journal;
                done.state = "activated";
                AtomicWrite(game_dir / kMoveJournal, FormatJournal(done), error);
                lock.reset();
                if (RemoveSource(game_dir, volumes, journal->from, error)) {
                    fs::remove(game_dir / kMoveJournal, ec);
                    note("the verified copy was activated and the old copy removed");
                } else {
                    recovery.pending = true;
                    note("the verified copy was activated; cleanup pending (" + error + ")");
                }
                return recovery;
            }
        }
    }
    const bool removed = RemoveManagedChild(*home, staging, kStagingPrefix, error) &&
                         (!Owns(root, journal->to) || RemoveOwnedRoot(*home, journal->to, error));
    if (removed) {
        fs::remove(game_dir / kMoveJournal, ec);
        note("the unfinished copy was removed; the installation stays at its location");
    } else {
        recovery.pending = true;
        note("the unfinished copy could not be removed (" + error + ")");
    }
    return recovery;
}

} // namespace dcp::android::storage
