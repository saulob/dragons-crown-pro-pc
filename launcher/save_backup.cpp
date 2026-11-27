#include "save_backup.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <sstream>
#include <system_error>

#include "save_data.h"
#include "save_discovery.h"

namespace dcp {
namespace {

std::string Timestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    char buffer[24];
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &time);
#else
    localtime_r(&time, &tm);
#endif
    std::strftime(buffer, sizeof(buffer), "%Y%m%d-%H%M%S", &tm);
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    char result[32];
    std::snprintf(result, sizeof(result), "%s-%03d", buffer, static_cast<int>(millis));
    return result;
}

bool ReadAllBytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return in.good() || in.eof();
}

bool WriteAllBytes(const std::filesystem::path& path, std::span<const uint8_t> bytes) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    return out.good();
}

bool WriteText(const std::filesystem::path& path, const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }
    out << text;
    out.flush();
    return out.good();
}

std::string MetaText(const BackupInfo& info) {
    std::ostringstream text;
    text << "timestamp=" << info.timestamp << "\n"
         << "title_id=" << info.title_id << "\n"
         << "data_slot=" << info.dir_name << "\n"
         << "original_path=" << info.original_path << "\n";
    return text.str();
}

std::string ValueOf(const std::string& line) {
    const size_t at = line.find('=');
    return at == std::string::npos ? std::string() : line.substr(at + 1);
}

constexpr size_t kMaxNameField = 32;
constexpr uintmax_t kMaxMetaBytes = 4096;
constexpr int kMaxNameAttempts = 100;

// Title ids and savedata folder names become part of a file name, so only a plain token is kept.
std::string NameToken(std::string_view text) {
    std::string token;
    for (const char ch : text.substr(0, std::min(text.size(), kMaxNameField))) {
        const bool plain = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
        token += plain ? ch : '_';
    }
    return token.empty() ? std::string("unknown") : token;
}

bool SamePath(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code first, second;
    const std::filesystem::path left = std::filesystem::weakly_canonical(a, first);
    const std::filesystem::path right = std::filesystem::weakly_canonical(b, second);
    return !first && !second && left == right;
}

bool PlainToken(const std::string& text) { return !text.empty() && text.size() <= kMaxNameField && NameToken(text) == text; }

std::string LowerAscii(std::string text) {
    for (char& ch : text) ch = (ch >= 'A' && ch <= 'Z') ? char(ch - 'A' + 'a') : ch;
    return text;
}

bool HasExtensionNoCase(const std::filesystem::path& path, std::string_view extension) {
    return LowerAscii(path.extension().string()) == extension;
}

bool Digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
}

// "20261122-101010-123", the stamp CreateBackup writes.
bool IsStamp(std::string_view text) {
    return text.size() == 19 && Digits(text.substr(0, 8)) && text[8] == '-' && Digits(text.substr(9, 6)) && text[15] == '-' &&
           Digits(text.substr(16, 3));
}

// The stamp and the save of a backup named the way CreateBackup names it:
// SAVE0_<stamp>[_<n>]_<title id>_<savedata folder>. Only a Pro title id is taken from a name.
struct NameParts {
    std::string timestamp;
    std::string title_id;
    std::string dir_name;
};
std::optional<NameParts> ParseBackupName(const std::string& stem) {
    constexpr std::string_view kPrefix = "SAVE0_";
    if (stem.rfind(kPrefix, 0) != 0 || stem.size() < kPrefix.size() + 19) return std::nullopt;
    NameParts parts;
    std::string_view rest = std::string_view(stem).substr(kPrefix.size());
    if (!IsStamp(rest.substr(0, 19))) return std::nullopt;
    parts.timestamp = std::string(rest.substr(0, 19));
    rest.remove_prefix(19);
    if (rest.size() > 1 && rest[0] == '_') {
        const size_t next = rest.find('_', 1);
        if (next != std::string_view::npos && Digits(rest.substr(1, next - 1))) {
            parts.timestamp += std::string(rest.substr(0, next));
            rest.remove_prefix(next);
        }
    }
    if (rest.size() < 12 || rest[0] != '_' || rest[10] != '_') return std::nullopt;
    const std::string title(rest.substr(1, 9));
    const std::string dir(rest.substr(11));
    if (!ProTitleInfo(title) || !PlainToken(dir)) return std::nullopt;
    parts.title_id = title;
    parts.dir_name = dir;
    return parts;
}

std::string TimeKey(std::filesystem::file_time_type modified, bool readable) {
    if (!readable) return {};
    const auto system = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        modified - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    const std::time_t time = std::chrono::system_clock::to_time_t(system);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &time);
#else
    localtime_r(&time, &tm);
#endif
    char buffer[24];
    std::strftime(buffer, sizeof(buffer), "%Y%m%d-%H%M%S-000", &tm);
    return buffer;
}

std::string TimeText(const std::string& key) {
    if (!IsStamp(std::string_view(key).substr(0, std::min<size_t>(key.size(), 19)))) return {};
    return key.substr(0, 4) + "-" + key.substr(4, 2) + "-" + key.substr(6, 2) + " " + key.substr(9, 2) + ":" + key.substr(11, 2) +
           ":" + key.substr(13, 2);
}

bool IsLink(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_symlink(std::filesystem::symlink_status(path, ec));
}

// Reads a .meta of at most kMaxMetaBytes. kInvalid when it is too large, unreadable or does not name a save in plain tokens.
BackupMeta ReadMeta(const std::filesystem::path& meta, BackupInfo& info) {
    std::error_code ec;
    if (IsLink(meta) || !std::filesystem::is_regular_file(meta, ec)) return BackupMeta::kInvalid;
    const uintmax_t meta_size = std::filesystem::file_size(meta, ec);
    if (ec || meta_size > kMaxMetaBytes) return BackupMeta::kInvalid;
    std::ifstream in(meta, std::ios::binary);
    if (!in) return BackupMeta::kInvalid;
    std::string text(static_cast<size_t>(meta_size), '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("title_id=", 0) == 0) {
            info.title_id = ValueOf(line);
        } else if (line.rfind("data_slot=", 0) == 0) {
            info.dir_name = ValueOf(line);
        } else if (line.rfind("original_path=", 0) == 0) {
            info.original_path = ValueOf(line);
        } else if (line.rfind("timestamp=", 0) == 0) {
            info.timestamp = ValueOf(line);
        }
    }
    if (!PlainToken(info.title_id)) info.title_id.clear();
    if (!PlainToken(info.dir_name)) info.dir_name.clear();
    if (info.timestamp.size() > kMaxNameField) info.timestamp.clear();
    if (info.original_path.size() > kMaxMetaBytes) info.original_path.clear();
    return info.title_id.empty() || info.dir_name.empty() ? BackupMeta::kInvalid : BackupMeta::kValid;
}

// Everything known about one backup .DAT without opening it. `meta` is the sidecar found beside it, or empty.
BackupInfo DescribeBackup(const std::filesystem::path& dat, const std::filesystem::path& meta, uintmax_t size,
                          std::filesystem::file_time_type modified, bool modified_readable) {
    BackupInfo info;
    info.file = dat;
    info.size = size;
    if (!meta.empty()) {
        info.meta = meta;
        info.meta_state = ReadMeta(meta, info);
    } else {
        info.meta_state = BackupMeta::kMissing;
    }
    if (info.meta_state != BackupMeta::kValid) {
        // What the launcher's own backup name says; a renamed file says nothing.
        info.title_id.clear();
        info.dir_name.clear();
        info.original_path.clear();
        if (const std::optional<NameParts> parts = ParseBackupName(dat.stem().string())) {
            info.title_id = parts->title_id;
            info.dir_name = parts->dir_name;
            if (info.timestamp.empty()) info.timestamp = parts->timestamp;
        }
    }
    const std::string file_time = TimeKey(modified, modified_readable);
    info.modified = TimeText(file_time);
    info.sort_key = !info.timestamp.empty() ? info.timestamp : file_time;
    return info;
}

} // namespace

std::optional<BackupInfo> DescribeBackupFile(const std::filesystem::path& dat) {
    std::error_code ec;
    if (IsLink(dat) || !std::filesystem::is_regular_file(dat, ec)) return std::nullopt;
    const uintmax_t size = std::filesystem::file_size(dat, ec);
    if (ec) return std::nullopt;
    const std::filesystem::file_time_type modified = std::filesystem::last_write_time(dat, ec);
    const bool readable = !ec;
    std::filesystem::path meta;
    const std::string stem = dat.stem().string();
    for (std::filesystem::directory_iterator it(dat.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        const std::filesystem::path& candidate = it->path();
        if (!HasExtensionNoCase(candidate, ".meta")) continue;
        if (candidate.stem().string() == stem) {
            meta = candidate;
            break;
        }
        if (meta.empty() && LowerAscii(candidate.stem().string()) == LowerAscii(stem)) meta = candidate;
    }
    return DescribeBackup(dat, meta, size, modified, readable);
}

bool BackupBelongsTo(const BackupInfo& backup, std::string_view title_id, std::string_view dir_name) {
    return backup.meta_state == BackupMeta::kValid && !backup.title_id.empty() && backup.title_id == title_id &&
           backup.dir_name == dir_name;
}

std::optional<std::string> WriteSaveAtomically(const std::filesystem::path& target, std::span<const uint8_t> bytes,
                                               bool (*validate)(std::span<const uint8_t>, std::vector<std::string>&)) {
    std::error_code ec;
    const std::filesystem::path folder = target.parent_path();
    std::filesystem::create_directories(folder, ec);
    const std::filesystem::path temporary = target.string() + ".tmp";
    std::filesystem::remove(temporary, ec);

    std::vector<std::string> problems;
    if (validate && !validate(bytes, problems)) {
        return "write refused: " + (problems.empty() ? std::string("invalid save") : problems.front());
    }
    if (!WriteAllBytes(temporary, bytes)) {
        std::filesystem::remove(temporary, ec);
        return "could not write the temporary copy";
    }
    std::vector<uint8_t> reopened;
    if (!ReadAllBytes(temporary, reopened) || reopened != std::vector<uint8_t>(bytes.begin(), bytes.end())) {
        std::filesystem::remove(temporary, ec);
        return "temporary copy did not reopen identically";
    }
    std::filesystem::rename(temporary, target, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        return "could not replace the save: " + ec.message();
    }
    std::vector<std::string> final_problems;
    if (validate) {
        std::vector<uint8_t> final_bytes;
        if (!ReadAllBytes(target, final_bytes) || !validate(final_bytes, final_problems)) {
            return "reopened save failed validation: " +
                   (final_problems.empty() ? std::string("unknown") : final_problems.front());
        }
    }
    return std::nullopt;
}

std::optional<BackupInfo> CreateBackup(const std::filesystem::path& backup_folder, const std::filesystem::path& save0_path,
                                       std::string_view title_id, std::string_view dir_name) {
    std::vector<uint8_t> bytes;
    if (!ReadAllBytes(save0_path, bytes)) {
        return std::nullopt;
    }
    std::error_code ec;
    std::filesystem::create_directories(backup_folder, ec);
    const std::string stamp = Timestamp();
    BackupInfo info;
    info.title_id = NameToken(title_id);
    info.dir_name = NameToken(dir_name);
    info.original_path = save0_path.string();
    const std::string base = "SAVE0_" + stamp + "_" + info.title_id + "_" + info.dir_name;
    for (int attempt = 0; attempt < kMaxNameAttempts; ++attempt) {
        const std::string suffix = attempt == 0 ? std::string() : "_" + std::to_string(attempt);
        info.timestamp = stamp + suffix;
        info.file = backup_folder / (base + suffix + ".DAT");
        info.meta = backup_folder / (base + suffix + ".meta");
        if (std::filesystem::exists(info.file, ec) || std::filesystem::exists(info.meta, ec)) {
            continue; // never overwrite
        }
        std::vector<uint8_t> written;
        if (!WriteAllBytes(info.file, bytes) || !ReadAllBytes(info.file, written) || written != bytes ||
            !WriteText(info.meta, MetaText(info))) {
            std::filesystem::remove(info.file, ec);
            std::filesystem::remove(info.meta, ec);
            return std::nullopt;
        }
        info.size = bytes.size();
        info.meta_state = BackupMeta::kValid;
        info.sort_key = info.timestamp;
        info.modified = TimeText(info.timestamp);
        return info;
    }
    return std::nullopt;
}

std::vector<BackupInfo> ListBackups(const std::filesystem::path& backup_folder) {
    std::vector<BackupInfo> backups;
    std::error_code ec;
    if (!std::filesystem::is_directory(backup_folder, ec)) {
        return backups;
    }
    struct Found {
        std::filesystem::path path;
        uintmax_t size = 0;
        std::filesystem::file_time_type modified;
        bool modified_readable = false;
    };
    std::vector<Found> dats;
    std::map<std::string, std::filesystem::path> metas;       // by exact stem
    std::map<std::string, std::filesystem::path> metas_lower; // by lower-case stem, for a copy that changed case
    for (std::filesystem::directory_iterator it(backup_folder, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        std::error_code type_ec;
        const std::filesystem::path& path = it->path();
        if (it->is_symlink(type_ec) || !it->is_regular_file(type_ec)) continue;
        if (HasExtensionNoCase(path, ".meta")) {
            metas.emplace(path.stem().string(), path);
            metas_lower.emplace(LowerAscii(path.stem().string()), path);
        } else if (HasExtensionNoCase(path, ".dat")) {
            Found found;
            found.path = path;
            found.size = it->file_size(type_ec);
            if (type_ec) continue;
            found.modified = it->last_write_time(type_ec);
            found.modified_readable = !type_ec;
            dats.push_back(std::move(found));
        }
    }
    backups.reserve(dats.size());
    for (const Found& found : dats) {
        const std::string stem = found.path.stem().string();
        std::filesystem::path meta;
        if (const auto exact = metas.find(stem); exact != metas.end()) {
            meta = exact->second;
        } else if (const auto folded = metas_lower.find(LowerAscii(stem)); folded != metas_lower.end()) {
            meta = folded->second;
        }
        backups.push_back(DescribeBackup(found.path, meta, found.size, found.modified, found.modified_readable));
    }
    std::sort(backups.begin(), backups.end(), [](const BackupInfo& a, const BackupInfo& b) {
        if (a.sort_key != b.sort_key) return a.sort_key > b.sort_key;
        return a.file.filename() > b.file.filename();
    });
    return backups;
}

namespace {

// The shared checks before a backup is deleted: it is a .DAT (with its own .meta, when it has one) directly inside the
// backup folder, still listed there exactly as the player saw it, and neither file is a link.
std::optional<std::string> DeleteChecked(const BackupInfo& backup, const std::filesystem::path& backup_folder,
                                         const std::function<std::optional<std::string>(const BackupInfo&)>& same_backup) {
    const bool has_meta = !backup.meta.empty();
    const bool named_like_a_backup = HasExtensionNoCase(backup.file, ".dat") &&
                                     (!has_meta || (HasExtensionNoCase(backup.meta, ".meta") &&
                                                    LowerAscii(backup.file.stem().string()) == LowerAscii(backup.meta.stem().string())));
    if (!named_like_a_backup || !SamePath(backup.file.parent_path(), backup_folder) ||
        (has_meta && !SamePath(backup.meta.parent_path(), backup_folder))) {
        return "this is not a backup in the backup folder";
    }
    for (const BackupInfo& listed : ListBackups(backup_folder)) {
        if (!SamePath(listed.file, backup.file)) continue;
        if (listed.meta.empty() != backup.meta.empty() || (has_meta && !SamePath(listed.meta, backup.meta))) {
            return "this backup changed since it was listed";
        }
        if (std::optional<std::string> problem = same_backup(listed)) return problem;
        if (IsLink(listed.file) || (has_meta && IsLink(listed.meta))) {
            return "this backup is a link, not a file";
        }
        std::error_code ec;
        if (!std::filesystem::remove(listed.file, ec) || ec) return "could not delete the backup file";
        if (!has_meta) return std::nullopt;
        std::filesystem::remove(listed.meta, ec);
        return ec ? std::optional<std::string>("the backup was deleted but its information file was not") : std::nullopt;
    }
    return "the backup no longer exists";
}

} // namespace

std::optional<std::string> DeleteBackup(const BackupInfo& backup, const std::filesystem::path& backup_folder,
                                        std::string_view title_id, std::string_view dir_name) {
    return DeleteChecked(backup, backup_folder, [&](const BackupInfo& listed) -> std::optional<std::string> {
        if (listed.title_id != title_id || listed.dir_name != dir_name) return "this backup belongs to another save";
        return std::nullopt;
    });
}

std::optional<std::string> DeleteListedBackup(const BackupInfo& backup, const std::filesystem::path& backup_folder) {
    return DeleteChecked(backup, backup_folder, [&](const BackupInfo& listed) -> std::optional<std::string> {
        if (listed.title_id != backup.title_id || listed.dir_name != backup.dir_name || listed.timestamp != backup.timestamp ||
            listed.meta_state != backup.meta_state || listed.size != backup.size) {
            return "this backup changed since it was listed";
        }
        return std::nullopt;
    });
}

std::optional<std::string> RestoreBackup(const BackupInfo& backup, const std::filesystem::path& save0_path,
                                         const std::filesystem::path& backup_folder, std::string_view title_id,
                                         std::string_view dir_name) {
    std::vector<uint8_t> bytes;
    if (!ReadAllBytes(backup.file, bytes)) {
        return "could not read the backup";
    }
    std::vector<std::string> problems;
    if (!ValidateSave(bytes, problems)) {
        return "the backup is not a valid save: " + (problems.empty() ? std::string("unknown") : problems.front());
    }
    std::error_code ec;
    if (std::filesystem::exists(save0_path, ec)) {
        if (!CreateBackup(backup_folder, save0_path, title_id, dir_name)) {
            return "could not back up the current save before restoring";
        }
    }
    if (std::optional<std::string> error = WriteSaveAtomically(save0_path, bytes, ValidateSave)) {
        return error;
    }
    std::vector<uint8_t> written;
    if (!ReadAllBytes(save0_path, written) || written != bytes) {
        return "the restored save did not read back identically";
    }
    return std::nullopt;
}

} // namespace dcp
