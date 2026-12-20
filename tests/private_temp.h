#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

#include <unistd.h>

// Points this process's temporary folder at a new folder of its own, so two runs never share one, and removes only it.
class PrivateTemp {
public:
    explicit PrivateTemp(std::string name) : prefix_(std::move(name) + '-') {
        namespace fs = std::filesystem;
        parent_ = fs::canonical(fs::temp_directory_path());
        bool unsafe = parent_ == parent_.root_path() ||
                      std::any_of(parent_.begin(), parent_.end(), [](const fs::path& part) { return part == ".git" || part == ".claude"; });
#ifdef DCP_SOURCE_DIR
        const fs::path source = fs::canonical(fs::path(DCP_SOURCE_DIR));
        unsafe |= std::mismatch(source.begin(), source.end(), parent_.begin(), parent_.end()).first == source.end();
#endif
        if (unsafe) throw std::runtime_error("the tests need a temporary directory outside the repository");
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = parent_ / (prefix_ + std::to_string(getpid()) + '-' + std::to_string(stamp));
        if (!fs::create_directory(path_)) throw std::runtime_error("the test directory is not new");
        for (size_t i = 0; i < std::size(kNames); ++i) {
            if (const char* value = std::getenv(kNames[i])) before_[i] = value;
            Set(kNames[i], path_.string());
        }
    }
    ~PrivateTemp() {
        namespace fs = std::filesystem;
        for (size_t i = 0; i < std::size(kNames); ++i) Set(kNames[i], before_[i]);
        std::error_code ec;
        const bool own = fs::symlink_status(path_, ec).type() == fs::file_type::directory && fs::canonical(path_, ec) == path_ &&
                         !ec && path_.parent_path() == parent_ && path_.filename().string().rfind(prefix_, 0) == 0;
        if (own) fs::remove_all(path_, ec);
        if (own && !ec) return;
        std::fprintf(stderr, "Unexpected test directory, or one that could not be removed: %s\n", path_.string().c_str());
        std::abort();
    }
    PrivateTemp(const PrivateTemp&) = delete;
    PrivateTemp& operator=(const PrivateTemp&) = delete;
    const std::filesystem::path& parent() const { return parent_; }

private:
#ifdef _WIN32
    static constexpr const char* kNames[] = {"TMP", "TEMP"};
    static void Set(const char* name, const std::string& value) { _putenv_s(name, value.c_str()); }
#else
    static constexpr const char* kNames[] = {"TMPDIR"};
    static void Set(const char* name, const std::string& value) { value.empty() ? unsetenv(name) : setenv(name, value.c_str(), 1); }
#endif
    std::string prefix_, before_[2];
    std::filesystem::path parent_, path_;
};
