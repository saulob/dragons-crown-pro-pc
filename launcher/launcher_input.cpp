#include "launcher_input.h"

#include <cstdio>

#include <SDL3/SDL.h>

#include "backends/imgui_impl_sdl3.h"

namespace dcp {
namespace {

std::string Identity(SDL_JoystickID id, const char* name, Uint16 vendor, Uint16 product) {
    char text[256];
    std::snprintf(text, sizeof(text), "id=%u name=\"%s\" vidpid=%04x:%04x", static_cast<unsigned>(id),
                  name ? name : "unknown", vendor, product);
    return text;
}

} // namespace

void ReadEveryGamepad() {
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
}

std::string InputLog::Note(const SDL_Event& event) {
    std::string line;
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_ADDED: {
        const SDL_JoystickID id = event.gdevice.which;
        if (gamepads_.insert(id).second) {
            const char* type = SDL_GetGamepadStringForType(SDL_GetGamepadTypeForID(id));
            line = "gamepad added " +
                   Identity(id, SDL_GetGamepadNameForID(id), SDL_GetGamepadVendorForID(id), SDL_GetGamepadProductForID(id)) +
                   " type=" + (type ? type : "unknown") + " connected=" + std::to_string(gamepads_.size());
        }
        break;
    }
    case SDL_EVENT_GAMEPAD_REMOVED: {
        const SDL_JoystickID id = event.gdevice.which;
        if (gamepads_.erase(id)) {
            if (active_ == id) {
                active_ = 0;
            }
            line = "gamepad removed id=" + std::to_string(id) + " connected=" + std::to_string(gamepads_.size());
        }
        break;
    }
    case SDL_EVENT_JOYSTICK_ADDED: {
        const SDL_JoystickID id = event.jdevice.which;
        if (!SDL_IsGamepad(id)) {
            line = "joystick without a gamepad mapping " +
                   Identity(id, SDL_GetJoystickNameForID(id), SDL_GetJoystickVendorForID(id), SDL_GetJoystickProductForID(id));
        }
        break;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (active_ != event.gbutton.which) {
            active_ = event.gbutton.which;
            line = "gamepad input from id=" + std::to_string(active_);
        }
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST: {
        const int focused = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED ? 1 : 0;
        if (focused != focused_) {
            focused_ = focused;
            line = focused ? "window focus gained" : "window focus lost";
        }
        break;
    }
    default:
        break;
    }
    if (line.empty() || lines_ >= kMaxLines) {
        return {};
    }
    ++lines_;
    return "Launcher: input: " + line;
}

} // namespace dcp
