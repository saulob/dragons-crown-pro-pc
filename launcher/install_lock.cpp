#include "install_lock.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <cerrno>
#include <chrono>
#include <map>
#include <string>
#include <thread>

namespace dcp {
namespace {

thread_local std::map<std::filesystem::path::string_type, int> g_depth;

const std::filesystem::path::string_type& Key(const std::filesystem::path& path) { return path.native(); }

} // namespace

// A holder removes the file before it releases the lock, and a lock only counts when the path still names the locked
// file: a process that locked a removed file retries on the new one, so two holders never share a path.
FileLock::FileLock(const std::filesystem::path& path, const std::function<void()>& after_open) : path_(path) {
    int& depth = g_depth[Key(path)];
    if (depth > 0) {
        ++depth;
        held_ = true;
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
#ifdef _WIN32
    // Deleting on close removes the file with the last handle; a file waiting for that denies access for a moment.
    for (int attempt = 0; attempt < 50; ++attempt) {
        HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        const DWORD error = handle == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (after_open) after_open();
        if (handle != INVALID_HANDLE_VALUE) {
            handle_ = handle;
            held_ = true;
            break;
        }
        if (error == ERROR_SHARING_VIOLATION) break;
        if (error != ERROR_ACCESS_DENIED || attempt == 49) {
            held_ = error != ERROR_ACCESS_DENIED;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
#else
    for (int attempt = 0; attempt < 5 && !held_; ++attempt) {
        const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0) {
            held_ = true;
            break;
        }
        if (after_open) after_open();
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
            const bool busy = errno == EWOULDBLOCK;
            close(fd);
            if (busy) break;
            held_ = true;
            break;
        }
        struct stat on_disk {}, opened {};
        if (stat(path.c_str(), &on_disk) == 0 && fstat(fd, &opened) == 0 && on_disk.st_ino == opened.st_ino &&
            on_disk.st_dev == opened.st_dev) {
            fd_ = fd;
            held_ = true;
        } else {
            close(fd);
        }
    }
#endif
    if (held_) {
        depth = 1;
    } else {
        g_depth.erase(Key(path));
    }
}

FileLock::~FileLock() {
    if (!held_) return;
    auto found = g_depth.find(Key(path_));
    if (found != g_depth.end() && --found->second > 0) return;
    if (found != g_depth.end()) g_depth.erase(found);
#ifdef _WIN32
    if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
#else
    if (fd_ >= 0) {
        unlink(path_.c_str());
        close(fd_);
    }
#endif
}

} // namespace dcp
