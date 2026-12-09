#include "game_process.h"

#include <cstdio>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <unistd.h>
#endif
#ifdef __ANDROID__
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <sys/file.h>
#endif

#include "dcp_launcher.h"

namespace dcp {
namespace {

bool ChoosesLauncher(const std::string& argument) {
    return argument == "--launcher" || argument.rfind("--dcp-skip-launcher", 0) == 0 || argument == kGameProcessArgument;
}

#ifdef _WIN32
std::wstring Wide(const std::string& text) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(length > 0 ? length : 0), L'\0');
    if (length > 0) {
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), length);
    }
    return wide;
}

// CommandLineToArgvW's rules: backslashes are literal unless they precede a quote.
std::wstring Quote(const std::wstring& argument) {
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return argument;
    }
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        quoted.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        backslashes = 0;
        quoted += c;
    }
    quoted.append(backslashes * 2, L'\\');
    quoted += L'"';
    return quoted;
}

PROCESS_INFORMATION g_game{};
#endif

} // namespace

bool SeparateGameProcessWanted(bool overlays_allowed, bool available) {
    return available && overlays_allowed;
}

std::vector<std::string> GameProcessArguments(const std::vector<std::string>& launcher_arguments,
                                              const std::string& log_file) {
    std::vector<std::string> arguments;
    for (size_t i = 0; i < launcher_arguments.size(); ++i) {
        if (launcher_arguments[i] == "--log" || launcher_arguments[i] == "--launcher-renderer") {
            ++i;
        } else if (!ChoosesLauncher(launcher_arguments[i])) {
            arguments.push_back(launcher_arguments[i]);
        }
    }
    arguments.emplace_back(kGameProcessArgument);
    if (!log_file.empty()) {
        arguments.emplace_back("--log");
        arguments.push_back(log_file);
    }
    return arguments;
}

#ifdef _WIN32
std::wstring WindowsCommandLine(const std::filesystem::path& executable, const std::vector<std::string>& arguments) {
    std::wstring command_line = Quote(executable.wstring());
    for (const std::string& argument : arguments) {
        command_line += L' ';
        command_line += Quote(Wide(argument));
    }
    return command_line;
}

bool CreateGameProcess(const std::filesystem::path& executable, const std::vector<std::string>& arguments,
                       std::string& error) {
    if (g_game.hProcess) {
        error = "The game process was already created.";
        return false;
    }
    std::wstring command_line = WindowsCommandLine(executable, arguments);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command_line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                        nullptr, &startup, &process)) {
        error = "Windows could not start it (error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    g_game = process;
    std::printf("Launcher: game process %lu created\n", process.dwProcessId);
    return true;
}
#else
bool CreateGameProcess(const std::filesystem::path&, const std::vector<std::string>&, std::string& error) {
    error = "The game runs in the launcher's process on this system.";
    return false;
}
#endif

#ifdef _WIN32
bool OtherProcessRunning(const std::filesystem::path& executable) {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }
    const std::wstring name = executable.filename().wstring();
    const DWORD self = GetCurrentProcessId();
    bool found = false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == self || _wcsicmp(entry.szExeFile, name.c_str()) != 0) {
            continue;
        }
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) {
            continue;
        }
        wchar_t image[32768];
        DWORD length = static_cast<DWORD>(std::size(image));
        if (QueryFullProcessImageNameW(process, 0, image, &length)) {
            std::error_code ec;
            found = std::filesystem::equivalent(std::filesystem::path(std::wstring(image, length)), executable, ec);
        }
        CloseHandle(process);
    }
    CloseHandle(snapshot);
    return found;
}
#elif defined(__ANDROID__)
bool OtherProcessRunning(const std::filesystem::path&) {
    const char* file = std::getenv(kGameLockVariable);
    const int fd = file && *file ? open(file, O_RDONLY | O_CLOEXEC) : -1;
    if (fd < 0) {
        return false;
    }
    const bool held = flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    close(fd);
    return held;
}

GameLock::GameLock(const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const int fd = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        return;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return;
    }
    fd_ = fd;
}

GameLock::~GameLock() {
    if (fd_ >= 0) {
        close(fd_);
    }
}
#else
bool OtherProcessRunning(const std::filesystem::path& executable) {
    const std::string self = std::to_string(getpid());
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string pid = it->path().filename().string();
        if (pid == self || pid.find_first_not_of("0123456789") != std::string::npos) {
            continue;
        }
        std::error_code link;
        const std::filesystem::path image = std::filesystem::read_symlink(it->path() / "exe", link);
        if (!link && std::filesystem::equivalent(image, executable, link)) {
            return true;
        }
    }
    return false;
}
#endif

} // namespace dcp

extern "C" int dcp_resume_game_process(void) {
#ifdef _WIN32
    using dcp::g_game;
    if (!g_game.hProcess) {
        return 0;
    }
    const bool resumed = ResumeThread(g_game.hThread) != static_cast<DWORD>(-1);
    if (!resumed) {
        TerminateProcess(g_game.hProcess, 1);
    }
    CloseHandle(g_game.hThread);
    CloseHandle(g_game.hProcess);
    g_game = {};
    return resumed ? 1 : 0;
#else
    return 0;
#endif
}
