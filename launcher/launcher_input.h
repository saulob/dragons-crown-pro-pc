// The launcher's controller input: which gamepads drive Dear ImGui, and what the session log says about them.
#pragma once

#include <set>
#include <string>

#include <SDL3/SDL_events.h>

namespace dcp {

// Call after ImGui_ImplSDL3_Init*, which by default reads only the first gamepad SDL lists.
void ReadEveryGamepad();

// Controller and focus changes of one launcher session, never one line per button press.
class InputLog {
public:
    static constexpr int kMaxLines = 48;

    // The line to print for this event; empty when it changes nothing worth logging.
    std::string Note(const SDL_Event& event);

private:
    std::set<SDL_JoystickID> gamepads_;
    SDL_JoystickID active_ = 0;
    int focused_ = -1; // unknown until the first focus event
    int lines_ = 0;
};

} // namespace dcp
