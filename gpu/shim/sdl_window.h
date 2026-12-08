// The game window. It is created, and its events are pumped, on the window thread (dcpgpu.cpp).
#pragma once
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>
#include "common/types.h"
#include "dcp_cursor.h"
#include "dcp_exit_shortcut.h"
#include "dcp_present.h"
#include "dcp_mouse_capture.h"
#include "dcp_renderer.h"

struct SDL_Window;
union SDL_Event;

namespace Frontend {

enum class WindowSystemType : u8 { Headless, Windows, X11, Wayland, Metal, Android };

struct WindowSystemInfo {
    void* display_connection = nullptr;
    void* render_surface = nullptr;
    float render_surface_scale = 1.0f;
    WindowSystemType type = WindowSystemType::Headless;
};

enum class GraphicsApi : u8 { Vulkan, OpenGL, Angle };

inline GraphicsApi GraphicsApiFor(DcpRenderer::Backend backend) {
    switch (backend) {
    case DcpRenderer::Backend::OpenGL:
        return GraphicsApi::OpenGL;
    case DcpRenderer::Backend::Direct3D11:
        return GraphicsApi::Angle;
    default:
        return GraphicsApi::Vulkan;
    }
}

class WindowSDL {
public:
    /// The window is created for one renderer: each API needs a different SDL window.
    WindowSDL(s32 width, s32 height, const char* title, GraphicsApi api);
    ~WindowSDL();
    s32 GetWidth() const { return width.load(std::memory_order_relaxed); }
    s32 GetHeight() const { return height.load(std::memory_order_relaxed); }
    /// Minimized or hidden, as the window thread last saw it; any thread.
    DcpPresent::WindowVisibility Visibility() const {
        return DcpPresent::WindowVisibility::Unpack(visibility_bits.load(std::memory_order_relaxed));
    }
    SDL_Window* GetSDLWindow() const { return window; }
#ifdef __ANDROID__
    /// The activity owns the surface and may replace or destroy it: GetWindowInfo binds the published one until
    /// UnbindSurface, and SurfaceGeneration changes with every replacement.
    WindowSystemInfo GetWindowInfo() const;
    u32 SurfaceGeneration() const;
    void UnbindSurface() const;
#else
    WindowSystemInfo GetWindowInfo() const { return window_info; }
    u32 SurfaceGeneration() const { return 0; }
    void UnbindSurface() const {}
#endif
    bool IsOpen() const { return is_open.load(std::memory_order_relaxed); }
    /// Processes pending window events. Returns false once the user closed the window.
    bool PollEvents();
    /// Asks for the same shutdown as closing the window. Callable from any thread; false when already requested.
    bool RequestClose() { return !close_requested.exchange(true); }
    /// Keyboard text entry for the system IME dialog; typed text shows in the title bar.
    void BeginTextInput(const std::string& initial, const std::string& prompt);
    /// 0 while typing, 1 confirmed (Enter), 2 cancelled (Escape); text is UTF-8.
    int PollTextInput(std::string& text);

private:
    std::atomic<s32> width, height;
    std::atomic<u8> visibility_bits{0};
    DcpPresent::WindowVisibility visibility; ///< window thread
    void ApplyWindowEvent(DcpPresent::WindowEvent event);
    void PublishSize(int w, int h);
    std::atomic<bool> is_open{true};
    std::atomic<bool> close_requested{false};
    std::mutex text_mutex;
    bool text_requested{}, text_active{};
    int display_mode = -1; ///< applied DcpSettings display mode (window thread)
    struct PadActivity {
        DcpCursor::ControllerState state;
        DcpCursor::ControllerActivityFilter filter;
    };
    void ApplyDisplayMode(int mode);
    void LogGamescopeWindow();
    void ToggleBorderless();
    void UpdateFpsTitle();
    void UpdateCursor();
    void UpdateMouseCapture();
    void ReleaseMouse();
    bool TrackControllerEvent(const SDL_Event& event);
    void RequestExitShortcut(DcpExitEvent route, u32 held_ms);
    void UpdateExitChord();
    void UpdateHighlightChord();
    unsigned HeldButtons() const;
    bool RightStickMoved(const SDL_Event& event) const;
    void HandleTouch(const SDL_Event& event, bool ui);
    std::unordered_map<u32, PadActivity> pad_activity; ///< window thread
    DcpCursor::State cursor; ///< window thread
    DcpMouseCapture::Tracker mouse_capture; ///< window thread
    DcpExitChord exit_chord{}; ///< window thread: the L1 + R1 + Options hold of each controller
    std::unordered_map<u32, bool> highlight_chord_down; ///< window thread: the Character Highlight chord of each controller
    DcpExitTelemetry exit_telemetry{}; ///< window thread
    bool mouse_blocked = false; ///< window thread: the last state given to the mouse input
    static constexpr u64 kModeSettleMs = 300;
    u64 mouse_settle_until = 0; ///< window thread: SDL ticks until which Always On waits after a window mode switch
    void RefreshTitle();
    std::chrono::steady_clock::time_point fps_started{};
    u64 fps_frames = 0;
    double fps = -1.0; ///< frame rate shown in the title; negative: none
    std::string title_shown;
    int text_state{};
    std::string text, text_prompt, base_title;
    void UpdateTextTitle();
    SDL_Window* window{};
    WindowSystemInfo window_info{};
};

} // namespace Frontend
