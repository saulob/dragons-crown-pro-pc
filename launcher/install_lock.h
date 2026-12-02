#pragma once

#include <filesystem>
#include <functional>

namespace dcp {

// An exclusive lock on a file that is removed when the lock is released. It is held across processes and threads; the
// same thread may take it again. held() is false only while another holder has it.
class FileLock {
public:
    // after_open runs between opening the file and locking it; only tests set it.
    explicit FileLock(const std::filesystem::path& path, const std::function<void()>& after_open = {});
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    bool held() const { return held_; }

private:
    std::filesystem::path path_;
    bool held_ = false;
#ifdef _WIN32
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

} // namespace dcp
