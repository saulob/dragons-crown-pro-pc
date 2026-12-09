// SPDX-License-Identifier: GPL-2.0-or-later
// The SDL3 functions the video core and the key settings call. SDL3 itself is not linked: its Android support needs
// SDL's own Java activity, and the surface, input and audio of this package are not SDL's. No keyboard, clipboard or
// SDL window exists here, and each function says so through its normal result.
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <time.h>

extern "C" {

void SDL_Delay(Uint32 ms) {
    const timespec wait{static_cast<time_t>(ms / 1000), static_cast<long>(ms % 1000) * 1000000L};
    nanosleep(&wait, nullptr);
}

SDL_InitFlags SDL_WasInit(SDL_InitFlags) {
    return 0;
}

const bool* SDL_GetKeyboardState(int* numkeys) {
    static const bool released[SDL_SCANCODE_COUNT] = {};
    if (numkeys) *numkeys = SDL_SCANCODE_COUNT;
    return released;
}

const char* SDL_GetScancodeName(SDL_Scancode) {
    return "";
}

SDL_Scancode SDL_GetScancodeFromName(const char*) {
    return SDL_SCANCODE_UNKNOWN;
}

bool SDL_SetClipboardText(const char*) {
    return false;
}

SDL_Window* SDL_GetWindowFromID(SDL_WindowID) {
    return nullptr;
}

float SDL_GetWindowPixelDensity(SDL_Window*) {
    return 1.0f;
}

void* SDL_LoadFile(const char* path, size_t* size) {
    if (size) *size = 0;
    FILE* file = path ? std::fopen(path, "rb") : nullptr;
    if (!file) return nullptr;
    char* data = nullptr;
    long length = 0;
    if (std::fseek(file, 0, SEEK_END) == 0 && (length = std::ftell(file)) >= 0 && std::fseek(file, 0, SEEK_SET) == 0) {
        data = static_cast<char*>(std::malloc(static_cast<size_t>(length) + 1));
    }
    if (data && std::fread(data, 1, static_cast<size_t>(length), file) != static_cast<size_t>(length)) {
        std::free(data);
        data = nullptr;
    }
    std::fclose(file);
    if (!data) return nullptr;
    data[length] = 0;
    if (size) *size = static_cast<size_t>(length);
    return data;
}

void SDL_free(void* memory) {
    std::free(memory);
}

size_t SDL_strlcpy(char* destination, const char* source, size_t size) {
    return strlcpy(destination, source, size);
}

int SDL_strcasecmp(const char* a, const char* b) {
    return strcasecmp(a, b);
}

int SDL_strncasecmp(const char* a, const char* b, size_t length) {
    return strncasecmp(a, b, length);
}

// The folder LauncherActivity copied the launcher's pictures to (launcher_host_android.cpp sets it).
const char* SDL_GetBasePath(void) {
    return std::getenv("DCP_ANDROID_BASE_PATH");
}

SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode, SDL_Keymod, bool) {
    return SDLK_UNKNOWN;
}

int SDL_GetVersion(void) {
    return SDL_VERSION;
}

SDL_DisplayID* SDL_GetDisplays(int* count) {
    if (count) *count = 0;
    return nullptr;
}

SDL_DisplayID SDL_GetPrimaryDisplay(void) {
    return 0;
}

const char* SDL_GetDisplayName(SDL_DisplayID) {
    return nullptr;
}

bool SDL_GetDisplayBounds(SDL_DisplayID, SDL_Rect*) {
    return false;
}

bool SDL_GetDisplayUsableBounds(SDL_DisplayID, SDL_Rect*) {
    return false;
}

float SDL_GetDisplayContentScale(SDL_DisplayID) {
    return 0.0f;
}

} // extern "C"
