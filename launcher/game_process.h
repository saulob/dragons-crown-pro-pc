// Windows, with Allow overlay programs on: Play starts the game as a new process of this program, so overlay programs
// attach to a clean game process instead of inheriting what entered the launcher's. Off keeps the game in this process.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace dcp {

inline constexpr char kGameProcessArgument[] = "--dcp-game";

#ifdef _WIN32
inline constexpr bool kSeparateGameProcessAvailable = true;
#else
inline constexpr bool kSeparateGameProcessAvailable = false;
#endif

bool SeparateGameProcessWanted(bool overlays_allowed, bool available = kSeparateGameProcessAvailable);

// launcher_arguments: this process's arguments, without the program. The game process gets them without the ones that
// choose the launcher, its renderer or the log, then --dcp-game and, when log_file is set, --log <log_file> (it continues that log).
std::vector<std::string> GameProcessArguments(const std::vector<std::string>& launcher_arguments,
                                              const std::string& log_file);

#ifdef _WIN32
std::wstring WindowsCommandLine(const std::filesystem::path& executable, const std::vector<std::string>& arguments);
#endif

// Creates the game process suspended, in this process's folder and environment; dcp_resume_game_process starts it.
// False, with the reason, when nothing was created.
bool CreateGameProcess(const std::filesystem::path& executable, const std::vector<std::string>& arguments,
                       std::string& error);

// True when another running process is this executable (the game started from it, or another launcher).
bool OtherProcessRunning(const std::filesystem::path& executable);

#ifdef __ANDROID__
// Every Android app process is app_process64, so the game is told apart by a lock held while it boots and runs: the
// file named by this variable, which OtherProcessRunning tests. The process may outlive the game, so the lock ends with
// the boot.
inline constexpr char kGameLockVariable[] = "DCP_ANDROID_GAME_LOCK";
class GameLock {
public:
    explicit GameLock(const std::filesystem::path& file);
    ~GameLock();
    GameLock(const GameLock&) = delete;
    GameLock& operator=(const GameLock&) = delete;
    bool held() const { return fd_ >= 0; }

private:
    int fd_ = -1;
};
#endif

} // namespace dcp
