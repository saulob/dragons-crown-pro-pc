// The launcher's window: SDL3, an SDL renderer and Dear ImGui. It exists only until Play or Quit, before the loader
// creates the game window and its Vulkan presenter, so only one SDL window and one ImGui context are alive at a time.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

#include "frame_pacer.h"
#include "launcher_input.h"
#include "launcher_renderer.h"
#include "placement.h"

struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Window;

namespace dcp {

struct HostOptions {
    std::string title;
    int width = 1280;  // logical, scaled by the display's content scale
    int height = 720;
    int min_width = 900;
    int min_height = 648; // every sidebar page fits at the compact row height
    std::optional<WindowPlacement> restore;  // used when it lies on a display
    bool hidden = false;                     // page screenshots without showing the window
    std::string renderer = std::string(kLauncherRendererAuto); // --launcher-renderer; never saved
    std::filesystem::path renderer_marker;                     // kRendererMarker in the user folder; empty: no recovery
    std::function<bool()> another_instance;                    // another copy of this program is running
};

// A message box of the system itself, for when no renderer opens. Independent of SDL's renderers and of Vulkan.
void ShowNativeError(const std::string& title, const std::string& text);

#ifdef __ANDROID__
// Screens of the Android app itself, opened by LauncherActivity (it polls NativeBridge.nativeLauncherAndroidAction).
// kImportPackage and kImportFolder open the system picker; its answer arrives through TakeAndroidPick.
enum class AndroidAction { kNone = 0, kImportPackage = 1, kImportFolder = 2, kRecovery = 3 };
void RequestAndroidAction(AndroidAction action);

// The system picker's answer. A package is an open descriptor the launcher then owns. A folder is first listed
// (kFolderScanned: its param.sfo, size and largest file); after the Install Game confirmation CopyAndroidFolder copies it
// into the chosen Game Storage (kCopying, done of total bytes) and it is installed from that copy (kFolder).
struct AndroidPick {
    enum class State { kNone, kCopying, kPackage, kFolder, kFolderScanned, kCancelled, kFailed };
    State state = State::kNone;
    int fd = -1;
    std::string path;
    std::string detail;
    std::string sfo;
    uint64_t done = 0, total = 0;
    uint64_t payload = 0, largest = 0;
};
// A finished answer once, then kNone; kCopying until the copy ends.
AndroidPick TakeAndroidPick();
// Stops the folder copy; the activity then reports kCancelled.
void CancelAndroidPick();
// Copies the scanned folder into <root>/install-source; an empty root forgets it (the confirmation was cancelled).
void CopyAndroidFolder(const std::string& root);

// The volumes the activity lists (game_storage.h ParseVolumes text) and a number that changes with every listing, as
// storage is mounted or removed. RefreshAndroidVolumes asks for a new listing.
std::string AndroidVolumes(uint64_t* serial = nullptr);
void RefreshAndroidVolumes();
// Keeps the screen on while a game storage operation runs.
void SetAndroidBusy(bool busy);
// The screen's density-independent pixel size in physical pixels; 0 when unknown.
float AndroidDisplayDensity();

// The GPU Driver section's commands: "import" opens the system picker, the rest run in the app
// (VulkanDriverStore.command). Each is answered with an English message and the refreshed catalog
// (android_driver_catalog.h), which stays empty when the app could not list the drivers.
void SendDriverCommand(const std::string& command);
struct DriverAnswer {
    bool ready = false;
    bool ok = true;
    std::string message;
    std::string catalog;
};
// The newest answer once; ready is false when none arrived since the last call.
DriverAnswer TakeDriverAnswer();
// The device and the driver the next game start loads, as the native driver policy sees them in this process.
struct AndroidDriverFacts {
    int api_level = 0;
    bool kgsl = false;
    uint32_t chip_id = 0;
    bool mali = false;
    bool drm_render_node = false;
    bool hooks_ready = false;
    int page_size = 0;
    uint32_t gpu_vendor_id = 0, gpu_device_id = 0;
    std::string gpu_name; // the GPU the game process kept at its last start; empty before one
    std::string gl_renderer, android_release;
    std::string next; // key=value lines of dcp_vulkan_driver_identity
};
AndroidDriverFacts AndroidDriverPolicyFacts();
#endif

class LauncherHost {
public:
    LauncherHost() = default;
    ~LauncherHost() { Close(); }
    LauncherHost(const LauncherHost&) = delete;
    LauncherHost& operator=(const LauncherHost&) = delete;

    // False when no window or renderer could be created; nothing is left open then and FailureText says why.
    bool Open(const HostOptions& options);
    const std::string& FailureText() const { return failure_text_; }
    // Shows the window once its first frame has been drawn. Does nothing when it was opened hidden.
    void Show();
    void Close();

    // Handles the window's events (F11 switches the launcher's own fullscreen) and sleeps until the next frame is due, at
    // most 60 per second; a hidden window is not limited. False once the window was closed.
    bool WaitForFrame();

    // Between these two the caller draws the launcher with ImGui. A capture path saves the frame as a PNG.
    void BeginFrame();
    void EndFrame(const ImVec4& clear, const char* capture_path = nullptr);

    bool Fullscreen() const;
    void SetFullscreen(bool fullscreen);
    std::optional<WindowState> State() const;

    // A picture for ImGui to draw (RGBA8, width * height * 4 bytes). The host owns it until Close; 0 when it could not be made.
    ImTextureID CreateTexture(const uint8_t* rgba, int width, int height);
    void DestroyTexture(ImTextureID texture);

    // The saved placement the window was opened with, when it lay on a display.
    const std::optional<WindowPlacement>& Restored() const { return restored_; }

private:
    struct Geometry;
    bool Fail(StartupFailure failure, const std::string& detail);
    SDL_Window* OpenWindow(const HostOptions& options, const Geometry& geometry);
    std::optional<RendererFailure> OpenRenderer(const HostOptions& options, const Geometry& geometry, std::string_view name,
                                                const RendererStep& reached);
    std::optional<RendererFailure> ProbeFirstFrame();
    void ReleaseWindow();
    bool PumpEvents();
    bool Minimized() const;
    void ConfigureVsync();
    void NoteFrameDrawn(int64_t now_ns, const FrameTimes& times);

    std::optional<WindowPlacement> restored_;
    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    ImGuiContext* imgui_ = nullptr;
    std::vector<SDL_Texture*> textures_;
    bool sdl_backend_ = false;
    bool renderer_backend_ = false;
    int pinned_modules_ = 0;
    std::string failure_text_;
    bool video_ = false;
    bool gamepad_ = false;
    bool hidden_ = false;
    bool quit_ = false;
    FramePacer pacer_;
    LoopMonitor monitor_;
    InputLog input_log_;
    std::string renderer_name_;
    int64_t frame_begin_ns_ = 0;
};

} // namespace dcp
