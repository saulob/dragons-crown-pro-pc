#include "dcp_launcher.h"
#include "startup_phase.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include <imgui.h>

#include "trg/headers.h"
#include "trg/launcher.h"
#include "trg/platform.h"

#include "android_gpu_record.h"
#ifdef __ANDROID__
#include "android_driver_page.h"
#include "android_storage_page.h"
#include "install_session.h"
#include "mobile_nav.h"
#include "on_screen_controller.h"
#endif
#include "character_art.h"
#include "controller_assignment.h"
#include "controller_prompts.h"
#include "game_patches.h"
#include "dcp_accent.h"
#include "editor_page.h"
#include "dcp_png.h"
#include "dcp_cheats.h"
#include "dcp_comms.h"
#include "dcp_displays.h"
#include "dcp_graphics.h"
#include "dcp_keyboard_player.h"
#include "dcp_pad_assign.h"
#include "dcp_resolution.h"
#include "dcp_touchscreen.h"
#include "dcp_voice.h"
#include "game_files.h"
#include "game_install.h"
#include "game_install_ui.h"
#include "install_source.h"
#include "game_process.h"
#include "graphics_cards.h"
#include "header_art.h"
#include "home_art.h"
#include "home_page.h"
#include "integrity_badge.h"
#include "online_lists.h"
#include "leaderboard_page.h"
#include "mobile_dialog.h"
#include "character_sync.h"
#include "combat_records.h"
#include "host.h"
#include "incident_page.h"
#include "launcher_quit.h"
#include "launcher_renderer.h"
#include "localization/ui_text.h"
#include "options.h"
#include "package_browser.h"
#include "page_icons.h"
#include "save_page.h"
#include "placement.h"
#include "play_gate.h"
#include "online_page.h"
#include "online_settings.h"
#include "character_integrity.h"
#include "voice_language_resources.h"
#include "online_view.h"
#include "paths.h"
#include "problem_dialog.h"
#include "prompts_patch.h"
#include "character_highlight_core.h"
#include "settings.h"
#include "shift_key.h"
#include "text_languages.h"
#include "trophy_page.h"
#include "update_config.h"
#include "updater/update_platform.h"
#include "updater/update_ui.h"
#include "utf8.h"

#ifndef DCP_PORT_VERSION
#define DCP_PORT_VERSION "unknown"
#endif
#define DCP_TRG_LAUNCHER_VERSION "1.1.0"

// Dear ImGui's SDL3 backend; it is not declared in its header.
ImGuiKey ImGui_ImplSDL3_KeyEventToImGuiKey(SDL_Keycode keycode, SDL_Scancode scancode);

namespace dcp {
namespace {

// A package the Android picker opened, shared with the install reading it; closed once neither holds it.
struct PickedDescriptor {
    int fd = -1;
    explicit PickedDescriptor(int descriptor) : fd(descriptor) {}
    PickedDescriptor(const PickedDescriptor&) = delete;
    PickedDescriptor& operator=(const PickedDescriptor&) = delete;
    ~PickedDescriptor() {
#ifndef _WIN32
        if (fd >= 0) close(fd);
#endif
    }
};

const char* TranslateLauncherText(const char* english) { return Tr(english); }

const ImVec4 kAccent = ImVec4(kAccentRed / 255.0f, kAccentGreen / 255.0f, kAccentBlue / 255.0f, 1.0f);
constexpr double kPlayFeedbackSeconds = 0.4;
constexpr char kPortTitle[] = "Dragon's Crown Pro PC";
const std::string kPortUrl = std::string("https://") + kPortRepository;

ImGuiKey ImGuiKeyOf(int scancode) {
    const SDL_Keycode keycode = SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(scancode), SDL_KMOD_NONE, false);
    return ImGui_ImplSDL3_KeyEventToImGuiKey(keycode, static_cast<SDL_Scancode>(scancode));
}

// The physical key behind a key ImGui reported; 0 when none is bindable.
int ScancodeOf(ImGuiKey key) {
    for (int scancode = 1; scancode < SDL_SCANCODE_COUNT; ++scancode) {
        if (dcp_key_bindable(scancode) && ImGuiKeyOf(scancode) == key) {
            return scancode;
        }
    }
    return 0;
}
std::string GameFilesHelp() {
    return Tr("Select your own legally obtained Dragon's Crown Pro PKG, or an already extracted game folder (the one "
              "with eboot.bin, sce_module and sce_sys). Supported: ") +
           SupportedBuildsText() +
           Tr(". The USA 1.01, Japanese 1.02 and 1.03 and Asia/Hong Kong 1.02 updates are installed over their "
              "respective 1.00 base packages. The game is prepared in the game folder next to the program (about 6 "
              "GB). The game itself is not included. Reinstalling keeps your saves and settings.");
}
#ifdef _WIN32
constexpr char kShowLauncherHelp[] = "Off starts the game directly. Hold Shift while starting to bring it back.";
#else
constexpr char kShowLauncherHelp[] =
    "Off starts the game directly. Hold Shift while starting, or start the program with --launcher, to bring it back.";
#endif
#ifndef __ANDROID__
constexpr char kWindowSizeHelp[] =
    "The game window's size in pixels in Windowed mode. The picture keeps its shape: other window shapes get black bars.";
constexpr char kGraphicsCardHelp[] =
    "Selects which graphics card renders the game. If the selected card is no longer available, the first available "
    "card is used.";
#endif
#ifdef _WIN32
constexpr char kRendererHelp[] =
    "Auto picks the best renderer and Vulkan version this system supports. Vulkan 1.3 is the standard renderer for "
    "modern graphics cards. Vulkan 1.2 and 1.1 are experimental modes for older graphics cards and drivers: they can be "
    "slower and still need specific hardware features, so not every Vulkan 1.2 or 1.1 card can run them. OpenGL and "
    "Direct3D 11 are experimental alternatives that render only part of the game's features. A choice other than Auto "
    "is used as is: when it cannot run, the game says what is missing. Takes effect the next time the game starts.";
#else
constexpr char kRendererHelp[] =
    "Auto picks the best renderer and Vulkan version this system supports. Vulkan 1.3 is the standard renderer for "
    "modern graphics cards. Vulkan 1.2 and 1.1 are experimental modes for older graphics cards and drivers: they can be "
    "slower and still need specific hardware features, so not every Vulkan 1.2 or 1.1 card can run them. OpenGL is an "
    "experimental alternative that renders only part of the game's features. A choice other than Auto is used as is: "
    "when it cannot run, the game says what is missing. Takes effect the next time the game starts.";
#endif
#ifndef __ANDROID__
constexpr char kMonitorHelp[] = "The display the game opens on.";
#endif
constexpr char kVSyncHelp[] = "On prevents tearing. Off allows it, for the lowest latency and G-Sync/FreeSync.";
constexpr char kPresentationHelp[] =
    "Controls how the rendered image fits a window or display with a different aspect ratio.";
constexpr char kUpscaleHelp[] =
    "Enlarges the game's picture to a bigger window with AMD FidelityFX Super Resolution 1. It has no effect when the "
    "window is the size of the render resolution or smaller.";
constexpr char kSharpenHelp[] =
    "Sharpens the final picture (AMD RCAS). It applies when the window is the size of the render resolution, or "
    "together with FSR 1 in a bigger window.";
constexpr char kAspectRatioHelp[] =
    "Sets the game's aspect ratio and the Window size choices. Automatic matches the selected display.";
constexpr char kAutomaticAspectName[] = "Automatic (Match Display)";
constexpr char kRenderResolutionHelp[] =
    "The resolution the game renders at. It is separate from the window size: the picture is scaled to the window. "
    "1440p and above need a powerful graphics card.";
constexpr char kRestrictedAspectRatioHelp[] =
    "This game build renders at 16:9; the other aspect ratios are not available for it.";
constexpr char kTrueUltrawideHelp[] =
    "Experimental. Expands gameplay beyond 16:9. Some scenes may show unintended background elements. Available with "
    "21:9 and 32:9.";
constexpr char kUnverifiedTrueUltrawideHelp[] =
    "This game build's scene projection is not verified; True Ultrawide is not available for it.";
constexpr char kTrueAspectRatioHelp[] =
    "Keeps the game's proportions and shows more of the stage above and below. Screens with a fixed picture stay "
    "16:9 with black bars. Off squeezes the 16:9 picture into the shape. Available with 16:10, 4:3 and 5:4.";
constexpr char kUnverifiedTrueAspectRatioHelp[] =
    "This game build's scene projection is not verified; True Aspect Ratio is not available for it.";
constexpr char kCameraModeHelp[] =
    "Original keeps the game's camera. Stable smooths small camera movements and zoom changes. Follow Player keeps "
    "the camera on your character, also online; with several players on this PC the screen stays shared. Scripted "
    "scenes keep their own camera. Also in the in-game Options menu (F1).";
constexpr char kCameraZoomHelp[] =
    "Dynamic keeps the game's automatic zoom. A percentage fixes the world's size against the game's single-player "
    "view: lower values show more of the stage, higher values show characters larger. Small rooms and the stage's edges can hold "
    "the view closer. The HUD does not change. Also in the in-game Options menu (F1).";
constexpr char kRestrictedRenderResolutionHelp[] =
    "This game build renders at its original size; the custom render resolutions are not available for it.";
constexpr char kAntiAliasingHelp[] =
    "SMAA smooths jagged edges on the finished picture, at a small cost in performance.";
constexpr char kAnisotropyHelp[] =
    "Sharper textures on floors and walls seen at an angle. Game uses the game's own filtering.";
constexpr char kTextLanguageHelp[] = "Language used by game menus and subtitles.";
constexpr char kFrameRateHelp[] =
    "60 FPS is the original game rate. 30 shows every second frame. 120 and faster draw extra frames between the "
    "game's own on supported game builds: game speed, animation timing and online play stay as they were, and "
    "characters, scenery and the camera move more smoothly. 144 and 165 draw 120, Unlimited up to 240, as far as the "
    "display allows with VSync on. They need more CPU and GPU power. 90, and game builds without support, show the "
    "last frame again instead. Applies the next time the game starts.";
#ifndef __ANDROID__
constexpr char kShowFpsTitleHelp[] = "Shows the frame rate in the window title: Dragon's Crown Pro | FPS: 60.00";
constexpr char kShowResolutionTitleHelp[] =
    "Shows the game's render resolution in the window title: Dragon's Crown Pro | 1920x1080";
#endif
constexpr char kFrameCounterHelp[] = "Shows the frame rate and frame time in a corner of the game.";
constexpr char kArachnophobiaHelp[] =
    "Redraws the Giant Spider as two soft cream bodies with two orange eyes, with no legs or fangs. Gameplay does not "
    "change. It rewrites one picture file in the installed game archive (a few seconds, reversible); the change is kept across reinstalls.";
constexpr char kControllerPromptsHelp[] =
    "The buttons the game's prompts show. Xbox rewrites the button pictures in the installed game archives (a few "
    "seconds, reversible); the change is kept across reinstalls.";
constexpr char kVoiceLanguageHelp[] =
    "The language of every spoken voice: your characters, resurrected and AI party members, NPCs, enemies and the "
    "narrator. Each keeps its own voice; only the language changes. Menu & Subtitles do not change. Game Default "
    "leaves the game's own choice. Applies at the next game start.";
constexpr char kControllerRumbleHelp[] = "Off disables controller vibration. Applies at the next game start.";
constexpr char kNintendoControlsHelp[] =
    "Swaps Cross with Circle and Square with Triangle on every controller. Japanese Menu Buttons and Controller prompts are separate settings. Applies at the next game start.";
#ifndef __ANDROID__ // the Android launcher has no Keyboard Player row
constexpr char kKeyboardPlayerHelp[] =
    "The player the keyboard plays. Auto shares Player 1 with the first controller, or plays it alone without one, and never "
    "takes a player from a controller. Player 1 to 4 keeps that player for the keyboard while another is free; controllers "
    "take the others. Disabled turns the keyboard off as a game controller; hotkeys, the Options menu and text entry keep "
    "working. Applies at the next game start.";
#endif
constexpr char kControllerExitShortcutHelp[] =
    "Hold L1 + R1 + Options for 2 seconds to close the game. Applies at the next game start.";
constexpr char kControllerCommsWheelHelp[] =
    "Opens the Comms Wheel in online rooms. Bare D-pad Up stays normal game input unless D-pad Up is selected. Applies at the next game start.";
constexpr char kMouseControlsEnabledHelp[] = "Enables mouse buttons, wheel and pointer controls during gameplay.";
constexpr char kMouseControlsHelp[] =
    "Used together with the keyboard and the controller while Mouse Controls is On. Each mouse button presses one "
    "control; choosing a control another button has moves it. Pointer Control hides the cursor and moves the game's "
    "pointer with the mouse; the interaction button then performs the pointer interaction.";
constexpr char kMouseButtonHelp[] = "Choose the control this mouse button presses.";
constexpr char kMouseButtonPointerControlHelp[] =
    "This button is Pointer Control. Pick another Pointer Control button below to use it for a control.";
constexpr char kMouseButtonInteractionHelp[] = "Also performs the pointer interaction while Pointer Control is active.";
constexpr char kMouseButtonInteractionAlwaysOnHelp[] =
    "This button is Pointer Interaction while Always On is selected. Pick another Pointer Interaction button below to use it "
    "for a control.";
constexpr char kPointerModeHelp[] =
    "Hold moves the game's pointer while the Pointer Control button is held. Always On moves it whenever the mouse is free "
    "for gameplay, which suits a trackpad.";
constexpr char kSteamDeckTrackpadHelp[] =
    "Auto moves the game's pointer with the Steam Deck trackpad in Gaming Mode without holding Pointer Control, and the "
    "trackpad click is the Pointer Interaction. Off keeps ordinary mouse behavior, for a mouse plugged into the Steam Deck.";
constexpr char kPointerControlHelp[] =
    "Hold this button and move the mouse to control the game's pointer. Releasing it goes back to normal play.";
constexpr char kPointerControlAlwaysOnHelp[] = "Not used while Always On is selected. The button is kept for Hold.";
constexpr char kPointerInteractionHelp[] =
    "While Pointer Control is active, this button performs the pointer interaction. It cannot be the same button as "
    "Pointer Control.";
constexpr char kPointerSensitivityHelp[] = "Controls how fast mouse movement moves the game's pointer.";
constexpr char kWheelHelp[] = "The button a wheel step presses. Off by default.";
constexpr char kTouchscreenModeHelp[] =
    "PS4 Touchpad moves the pointer by dragging your finger, like the touchpad of the PS4 version. PS Vita Direct Touch "
    "places the pointer where you touch the screen and a quick tap clicks there. Only physical touchscreens are affected, "
    "never a controller's touchpad. Applies at the next game start.";
constexpr char kSkipIntroHelp[] = "Skip startup logos and the opening movie and go straight to the title screen";
constexpr char kJapaneseMenuButtonsHelp[] =
    "Off: %s confirms and %s cancels in menus. On: %s confirms and %s cancels, as in the Japanese release. Combat "
    "controls do not change. Applies at the next game start.";
constexpr char kStorySkipOfferHelp[] = "Offers the game's built-in story skip when creating a new character";
constexpr char kTutorialSkipOfferHelp[] = "Lets new characters choose whether to begin the tutorial";
constexpr char kUnlockGalleryHelp[] = "Unlocks all Gallery content while enabled without changing save progress";
constexpr char kBossBattleUnverifiedText[] = "Not available for this build yet: its executable has not been checked.";
constexpr char kEnableBossBattleHelp[] =
    "Adds Boss Battle to the Dragon's Haven Inn menu, after Report adventurers. Fights there never change campaign "
    "progress. Online, only the host needs this option; guests with a compatible version join automatically.";
constexpr char kAiCompanionCookingHelp[] = "Allow AI-controlled companions to prepare and serve food during cooking camps.";
constexpr char kAiCompanionCookingUnverifiedText[] = "Not available for this build yet: its cooking camp has not been checked.";
constexpr char kStopCookingTimerHelp[] =
    "Stops the cooking countdown, allowing you to cook at your own pace. Turn it off to resume the countdown.";
constexpr char kShareBossBattleStatisticsHelp[] =
    "Sends your Boss Battle results (boss, class, level, difficulty, outcome, fight time and integrity) to the "
    "community server, also without Online Play. No save, inventory or name is sent, and these statistics are never "
    "shown in public rankings: the Leaderboards come from Online Play. Off discards results not sent yet. Applies at "
    "the next game start.";
#ifdef __ANDROID__
constexpr char kQuadRenderingHelp[] =
    "How Vulkan draws the game's four-cornered shapes. Default uses tessellation. Geometry Shader and Indexed Triangles "
    "are experimental routes for GPUs that draw some sprites or overlays wrong. Applies at the next game start.";
constexpr char kPerformanceHintsHelp[] =
    "Tells Android how much CPU time the game's simulation and rendering threads need each frame, so it can raise or "
    "lower CPU clocks. It may reduce stutter or heat on some devices. Applies at the next game start.";
constexpr char kPerformanceHintsUnavailableHelp[] = "Needs Android 13 or newer.";
constexpr char kShareDeviceDiagnosticsHelp[] =
    "Sends one anonymous report after each game run: Android version, device and SoC model, GPU, graphics driver, "
    "RAM size group, display, render resolution, game and app version, frame rate and frame times, memory use, and "
    "how the run ended (normal exit, crash, freeze). No account, name, save, log, serial number or other device "
    "identifier is sent. Off discards reports not sent yet. Bug reports are separate and always ask first.";
#endif
constexpr char kCharacterHighlightChordHelp[] =
    "Highlights your locally controlled character on this screen only: the chord on a controller outlines the player it "
    "drives, and again turns it off. Never shared online; every session starts with it off.";
constexpr char kUnlockLabyrinthHelp[] =
    "Opens the Labyrinth of Chaos as soon as the Stables are available. Floors, rewards and progress stay the game's own.";
constexpr char kUnlockUltimateTowerHelp[] =
    "Lets the Temple change the difficulty to Ultimate as soon as the Stables are available. On Ultimate, the Stables "
    "lead to the Tower of Mirages. Nothing is marked as cleared. A character on Ultimate stays on it when this is "
    "turned Off: change back to Normal at the Temple first.";
constexpr char kAllowOverlayProgramsHelp[] =
    "For programs that draw over games (recording, chat, store and performance overlays). On, PLAY starts the game as a "
    "separate program from this launcher, so they can attach to it cleanly. Off starts the game the usual way.";

enum class PatchAction { kPrompts, kSafeMode, kRestore };

trg::Theme LauncherTheme() {
    trg::Theme theme = trg::Theme::Midnight().WithAccent(kAccent);
    // Warnings stay red-orange so they are never mistaken for the gold accent.
    theme.warn = ImVec4(0.47f, 0.18f, 0.10f, 1.0f);
    theme.warn_dot = ImVec4(1.0f, 0.45f, 0.30f, 1.0f);
#ifdef __ANDROID__
    // Solid, darker surfaces and brighter secondary text for a small screen.
    theme.panel = ImVec4(0.043f, 0.059f, 0.110f, 1.0f);
    theme.popup = ImVec4(0.063f, 0.086f, 0.155f, 1.0f);
    theme.dim = ImVec4(0.720f, 0.780f, 0.890f, 1.0f);
#endif
    return theme;
}

trg::HeaderPainter LauncherHeader(std::function<ImTextureID(int, int)> art, float art_aspect) {
    const trg::HeaderPainter gradient = trg::headers::Gradient(
        IM_COL32(12, 18, 26, 255), IM_COL32(62, 42, 12, 255), IM_COL32(8, 34, 44, 255), IM_COL32(8, 10, 16, 255));
    return [gradient, art = std::move(art), art_aspect](const trg::HeaderContext& c) {
        gradient(c);
        const auto fade = [&c](float share) {
            const ImU32 clear = trg::Col(c.theme.bg, 0.0f), solid = trg::Col(c.theme.bg);
            c.draw->AddRectFilledMultiColor(ImVec2(c.min.x, c.max.y - (c.max.y - c.min.y) * share), c.max, clear, clear, solid, solid);
        };
        fade(kHeaderFade);
        // The PNG carries its own left and bottom fades, so it goes over the faded gradient unchanged.
        const float right = c.max.x - c.reserved_right;
        const HeaderArtRect rect = PlaceHeaderArt(c.min.y, right, c.max.y, art_aspect);
        const float framebuffer = std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f);
        const ImTextureID texture = art(static_cast<int>((rect.max_x - rect.min_x) * framebuffer + 0.5f),
                                        static_cast<int>((rect.max_y - rect.min_y) * framebuffer + 0.5f));
        if (texture == ImTextureID{}) {
            return;
        }
        c.draw->PushClipRect(c.min, c.max, true);
        for (const HeaderArtStrip& strip : SplitHeaderArt(rect)) {
            c.draw->AddImage(ImTextureRef(texture), ImVec2(strip.min_x, rect.min_y), ImVec2(strip.max_x, rect.max_y),
                             ImVec2(strip.min_u, 0.0f), ImVec2(strip.max_u, 1.0f));
        }
        if (c.reserved_right > 0.0f) {  // the art ends before the header's button
            const ImU32 clear = trg::Col(c.theme.bg, 0.0f), solid = trg::Col(c.theme.bg);
            c.draw->AddRectFilledMultiColor(ImVec2(right - 32.0f * c.scale, c.min.y), ImVec2(right, c.max.y), clear, solid,
                                            solid, clear);
            c.draw->AddRectFilled(ImVec2(right, c.min.y), c.max, solid);
        }
        c.draw->PopClipRect();
    };
}

__attribute__((format(printf, 1, 2))) void Log(const char* format, ...) {
    std::printf("Launcher: ");
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::printf("\n");
}

trg::Fonts LauncherFonts(float size) {
#ifdef __ANDROID__
    // TRG looks for the desktop systems' fonts; Android's own family is Roboto.
    trg::Fonts fonts;
    fonts.size = size;
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    const auto add = [&](const char* path) {
        std::error_code ec;
        return std::filesystem::exists(path, ec) ? atlas->AddFontFromFileTTF(path, size) : nullptr;
    };
    fonts.regular = add("/system/fonts/Roboto-Regular.ttf");
    fonts.bold = add("/system/fonts/Roboto-Bold.ttf");
    if (!fonts.regular) fonts.regular = atlas->AddFontDefault();
    return fonts;
#else
    return trg::LoadSystemFonts(size);
#endif
}

bool LoadLauncherImage(const char* file, DcpPng::Image& image) {
    const char* base = SDL_GetBasePath();
    if (!base) {
        return false;
    }
    const std::filesystem::path path = PathFromUtf8(base) / "assets" / "launcher" / file;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    const std::vector<unsigned char> encoded((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!DcpPng::DecodeRgba(encoded.data(), encoded.size(), image)) {
        Log("launcher image could not be decoded: %s", Utf8(path).c_str());
        return false;
    }
    return true;
}

ImTextureID LoadSponsorIcon(LauncherHost& host) {
    DcpPng::Image image;
    if (!LoadLauncherImage("sponsor-heart.png", image)) {
        return ImTextureID{};
    }
    // Transparent texels are white too, so linear filtering does not darken the heart's edge.
    for (size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        if (image.rgba[i + 3] == 0) {
            image.rgba[i] = image.rgba[i + 1] = image.rgba[i + 2] = 255;
        }
    }
    return host.CreateTexture(image.rgba.data(), image.width, image.height);
}

const char* StatusTitle(GameFileState state) {
    switch (state) {
    case GameFileState::kValid: return Tr("Ready to play");
    case GameFileState::kMissing: return Tr("Game files needed");
    case GameFileState::kDifferentVersion: return Tr("Different version of Dragon's Crown Pro");
    case GameFileState::kReadError: return Tr("Could not read the game files");
    }
    return "";
}

std::string StatusDetail(GameFileState state) {
    switch (state) {
    case GameFileState::kValid: return "";
    case GameFileState::kMissing: return Tr("Install the game from your own .pkg file.");
    case GameFileState::kDifferentVersion: return Tr("Install a supported build from your own .pkg file.");
    case GameFileState::kReadError: return Tr("Check that the game folder can be read, then install again.");
    }
    return "";
}

GameCheck CheckAndLog(const GamePaths& paths) {
    const GameCheck check = CheckGameFiles(paths);
    Log("game files in %s: %s%s%s%s", Utf8(paths.app0).c_str(), StateName(check.state), check.detail.empty() ? "" : " (",
        check.detail.c_str(), check.detail.empty() ? "" : ")");
    if (check.build) {
        Log("build %s, language archive %s", check.build->label, check.build->translation->archive);
    }
    if (!check.eboot_sha256.empty()) {
        Log("eboot.bin SHA-256 %s", check.eboot_sha256.c_str());
    }
    if (check.build && !check.eboot_canonical_sha256.empty()) {
        Log("executable canonical SHA-256 %s (%s), build %s, registered canonical fingerprint %s", check.eboot_canonical_sha256.c_str(),
            kCanonicalAlgorithm, check.build->label, check.build->eboot_canonical_sha256 ? "yes" : "no");
    }
    if (check.executable_match == ExecutableMatchKind::kCanonicalFingerprint && check.build) {
        Log("eboot.bin matched %s by canonical executable fingerprint %s (%s wrapper)", check.build->label,
            check.eboot_canonical_sha256.c_str(), ExecutableFormatName(check.executable_format));
    }
    return check;
}

std::filesystem::path SettingsPath(const DcpLauncherConfig& config) {
    if (config.settings_file && *config.settings_file) {
        return PathFromUtf8(config.settings_file);
    }
    return PathFromUtf8(config.user_dir ? config.user_dir : "user") / "dcp.ini";
}

bool SeparateGameProcess(const DcpLauncherConfig& config, const LauncherSettings& settings) {
    return config.game_process && SeparateGameProcessWanted(settings.GetBool(kAllowOverlayProgramsKey, false));
}

// The saved settings are final here: the game process reads them from the same file.
bool StartGameProcess(const DcpLauncherConfig& config, std::string& error) {
    Log("starting overlay-compatible game process");
    const std::vector<std::string> arguments =
        GameProcessArguments(trg::update::CurrentProcessArguments(), config.log_file ? config.log_file : "");
    if (!CreateGameProcess(trg::update::CurrentExecutablePath(), arguments, error)) {
        Log("could not start the game process: %s", error.c_str());
        return false;
    }
    return true;
}

enum class Outcome { kRunning, kPlay, kQuit };

std::string RequestedRenderer(const DcpLauncherConfig& config) {
    return config.launcher_renderer && *config.launcher_renderer ? config.launcher_renderer : std::string(kLauncherRendererAuto);
}

bool SoftwareRecovery(const DcpLauncherConfig& config) {
    return RequestedRenderer(config) == kLauncherRendererSoftware;
}

// A launcher window opened from the user folder remembers a renderer attempt that never returned (kRendererMarker).
// Android's own host opens no SDL renderer.
void RecordRendererAttempts(HostOptions& options, const DcpLauncherConfig& config) {
#ifdef __ANDROID__
    (void)options;
    (void)config;
#else
    options.renderer_marker = PathFromUtf8(config.user_dir ? config.user_dir : "user") / kRendererMarker;
    options.another_instance = [] { return OtherProcessRunning(trg::update::CurrentExecutablePath()); };
#endif
}

#ifndef __ANDROID__
// The gamepads SDL lists in the launcher process, which the game lists the same way; one entry per model.
std::vector<DetectedController> DetectControllers() {
    std::vector<DetectedController> found;
    if (!SDL_WasInit(SDL_INIT_GAMEPAD)) {
        return found;
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; ++i) {
        const SDL_GUID guid = SDL_GetGamepadGUIDForID(ids[i]);
        const char* name = SDL_GetGamepadNameForID(ids[i]);
        found.push_back({dcp_pad_assign_key_from_guid(guid.data, sizeof(guid.data)), name ? name : "Controller",
                         SDL_GetGamepadVendorForID(ids[i]), SDL_GetGamepadProductForID(ids[i]), 1});
    }
    SDL_free(ids);
    return GroupControllers(found);
}

void LoadUserControllerMappings(const std::filesystem::path& settings_file) {
    const std::string mappings = (settings_file.parent_path() / "gamecontrollerdb.txt").string();
    if (SDL_GetPathInfo(mappings.c_str(), nullptr)) {
        SDL_AddGamepadMappingsFromFile(mappings.c_str());
    }
}
#endif

class LauncherApp {
public:
    LauncherApp(const DcpLauncherConfig& config, LauncherSettings& settings, GamePaths paths, GameCheck check)
        : config_(config), settings_(settings), paths_(std::move(paths)), files_(check.state), build_(check.build),
          text_languages_(InstalledTextLanguages(paths_.app0, build_)) {}

    bool game_process_started() const { return game_process_started_; }

    const std::string& failure_text() const { return host_.FailureText(); }

    // Runs the launcher window until Play or Quit. False when no window could be opened; failure_text says why.
    bool Run(Outcome& outcome) {
        HostOptions options;
        options.title = kGameTitle;
        const WindowPlacement saved = ReadPlacement(settings_);
        if (PlacementIsSet(saved)) {
            options.restore = saved;
        }
        // DCP_LAUNCHER_SHOTS=<folder> (tests/launcher_shots.cpp): every page into the folder, hidden, then quit.
        const char* shots = std::getenv("DCP_LAUNCHER_SHOTS");
        options.hidden = shots != nullptr;
        options.renderer = RequestedRenderer(config_);
        if (!options.hidden) {
            RecordRendererAttempts(options, config_);
        }
        dcp_startup_phase("launcher opening");
        if (!host_.Open(options)) {
            return false;
        }
        displays_ = ListDisplays();
        prompts_installed_ = InstalledPrompts();
        xbox_available_ = build_ && XboxPromptsAvailable(paths_.app0, *build_, XboxPromptsPatch());
        voice_languages_ = VoiceLanguagesOffered(paths_.app0, build_);
        Log("controller prompts: %s installed", PromptStyleKey(prompts_installed_));
        safe_mode_installed_ = InstalledSafeMode(paths_.app0);
        Log("arachnophobia safe mode: %s installed", safe_mode_installed_ ? "on" : "off");
        placement_ = PlacementTracker(host_.Restored());
        fonts_ = LauncherFonts(trg::layout::kTextBody);
        if (LoadLauncherImage("header-art.png", header_art_image_)) {
            header_art_aspect_ = float(header_art_image_.width) / float(header_art_image_.height);
        }
        LoadLauncherImage("home_background.png", home_art_image_);
        sponsor_icon_ = LoadSponsorIcon(host_);
        if (const int recovered = RecoverStoppedSaves(
                UserDir(), [] { return OtherProcessRunning(trg::update::CurrentExecutablePath()); })) {
            Log("saves: %d save(s) a stopped game left mid-save were put back", recovered);
        }
        trophy_page_ = std::make_unique<TrophyPage>(host_, UserDir());
        online_page_ = std::make_unique<OnlinePage>(UserDir(), [this] { return std::string(build_ ? build_->title_id : ""); });
        online_page_->SetTrophyGame([this] { return files_ == GameFileState::kValid ? paths_.app0 : std::filesystem::path(); });
        leaderboard_page_ = std::make_unique<LeaderboardPage>(UserDir(), LeaderboardHooks{
            [this] { return online_page_ ? &online_page_->client() : nullptr; },
            [this] {
                if (!ConfirmLeaderboards(settings_)) Log("leaderboards: could not save the confirmation");
            },
            [this] { OpenOnline(OnlineTab::kSettings); },
            [this] { GoTo(PageId::kTrophies); },
            [this] { return LocalSnapshotLoader(); },
            [this](const FileIconAsset& icon, int pixels) { return FileIconTexture(icon, pixels); },
            [this](const std::filesystem::path& png) { return trophy_page_->IconFor(png); },
            [this](int class_index, int pixels) { return home_page_ ? home_page_->ClassFace(class_index, pixels) : ImTextureID{}; },
            [this] {
                settings_.Set(kLeaderboardParticipationKey, "1");
                settings_.SaveNow({{kLeaderboardParticipationKey, "1"}});
            },
            [this](trg::Ui& ui, const char* title, float width, const std::vector<home::RankedClass>& ranked) {
                if (home_page_) home_page_->DrawClassPanel(ui, title, width, ranked);
            },
        });
        SetIntegrityIconSource([this](const FileIconAsset& icon, int pixels) { return FileIconTexture(icon, pixels); });
        SetClientIconSource([this](const FileIconAsset& icon, int pixels) { return FileIconTexture(icon, pixels); });
        editor_page_ = std::make_unique<EditorPage>(
            host_, UserDir(), [this] { return EditorGame{RootsOf(paths_), build_}; },
            [this] {
                const TextLanguage& language = LauncherDisplayLanguage(build_, LauncherLanguage());
                return EditorLanguage{std::string(language.suffix), std::string(language.translation)};
            },
            &save_selection_, [this] {
                if (online_page_) online_page_->InvalidateCharacters();
                if (leaderboard_page_) leaderboard_page_->InvalidateLocal();
                if (save_page_) save_page_->MarkStale();
            });
        save_page_ = std::make_unique<SavePage>(UserDir(), save_selection_, SavePageHooks{
            [this](SavePick pick) { ChooseForSavePage(pick); },
            [](const std::filesystem::path& folder) { trg::OpenInFileManager(Utf8(folder)); },
            [this] { GoTo(PageId::kEditor); },
            [this] { return editor_page_ && editor_page_->dirty(); },
            [this] { return play_.starting(); },
            [this] { return build_; },
            [](const std::string& diagnostic) {
                Log("save import: %s", diagnostic.c_str());
                std::fflush(stdout);
            },
        });
        incident_page_ = std::make_unique<IncidentPage>(IncidentPlaces());
        {
            net::OnlineConfig online = ReadOnlineConfig(settings_.file());
            net::apply_environment(online);
            incident_page_->CheckReports(online);
            home_page_ = std::make_unique<HomePage>(
                home::HomeSources{home::kReleasesUrl, home::StatsUrlForLobby(online.lobby), UserDir() / "home_stats.cache",
                                  UserDir() / "home_service.cache",
                                  [](std::string_view note) { Log("startup: %.*s", int(note.size()), note.data()); }},
                shots ? home::Fetch() : home::HttpFetch(std::string("DragonsCrownProPC-Launcher/") + DCP_PORT_VERSION),
                HomeHooks{[this] { return files_ == GameFileState::kValid; }, [this] { launcher_->RequestPlay(); },
                          [this] { GoTo(PageId::kPlay); }, [this] { OpenOnline(OnlineTab::kLobby); },
                          [this] { return ArtSourcesOf(paths_.app0, build_ ? build_->regional_archive : nullptr); },
                          [this](const uint8_t* rgba, int width, int height) { return host_.CreateTexture(rgba, width, height); },
                          [this](ImTextureID texture) { host_.DestroyTexture(texture); },
                          [this](const FileIconAsset& icon, int pixels) { return FileIconTexture(icon, pixels); }});
        }
        trg::SetTranslator(&TranslateLauncherText);
        localization::SetActiveLanguage(LauncherLanguage());
        launcher_ = std::make_unique<trg::Launcher>(MakeConfig());
        if (!RecompLauncherManagesUpdates()) {
            updater_ = std::make_unique<trg::update::UpdateController>(MakeUpdateConfig(InstallDir()));
            updater_->StartCheck();
        }
        ApplySavedPatches();

#ifdef __ANDROID__
        storage_ = std::make_unique<AndroidStoragePage>(GameDir(), [](const std::string& line) { Log("%s", line.c_str()); });
        storage_->SetVolumes(android::storage::ParseVolumes(AndroidVolumes(&volumes_serial_)));
#endif
        // Interrupted operations on a storage that is absent wait until it is back.
        if (GameStorageUsable()) {
            if (!FinishInterruptedRemovals(RootsOf(paths_))) {
                Log("an interrupted update removal could not be finished yet");
            }
            if (!FinishInterruptedInstalls(RootsOf(paths_))) {
                Log("an interrupted game installation could not be put back yet");
            }
        }
        installed_builds_ = InstalledBuilds(RootsOf(paths_));
#ifdef __ANDROID__
        storage_->Refresh(!installed_builds_.empty());
#endif

        outcome = Outcome::kRunning;
        host_.BeginFrame();
        outcome = Frame();
        host_.EndFrame(LauncherTheme().bg);
        host_.Show();
        Log("shown");
        dcp_startup_phase("launcher running");

        const double shown_at = ImGui::GetTime();
        int frames_shown = 0;
        bool graphics_pending = true;
        while (outcome == Outcome::kRunning) {
            if (!host_.WaitForFrame()) {
                outcome = Outcome::kQuit;
                break;
            }
            host_.BeginFrame();
            outcome = Frame();
            std::string shot;
            if (shots) {
                constexpr int kFramesPerPage = 8;
                const int page = frames_ / kFramesPerPage;
                if (page >= static_cast<int>(std::size(kPageOrder))) {
                    outcome = Outcome::kQuit;
                } else if (frames_ % kFramesPerPage == 0) {
                    launcher_->GoToPage(page);
                } else if (frames_ % kFramesPerPage == kFramesPerPage - 1) {
                    shot = std::string(shots) + "/page_" + std::to_string(page) + "_" + PageName(kPageOrder[page]) + ".png";
                }
                ++frames_;
            }
            host_.EndFrame(LauncherTheme().bg, shot.empty() ? nullptr : shot.c_str());
            if (graphics_pending && GraphicsProbeDue(++frames_shown, ImGui::GetTime() - shown_at)) {
                graphics_pending = false;
                DetectGraphics();
            }
        }
        dcp_startup_phase("launcher loop ended");
        if (!skip_finish_save_) {
            SavePlacement(placement_.Flush());
        }
        if (updater_) {
            updater_->Cancel();
            if (updater_->Busy()) {
                // Do not join a network call on the UI thread when the launcher leaves.
                updater_.release();
            }
        }
        launcher_.reset();
        home_page_.reset();
        trophy_page_.reset();
        leaderboard_page_.reset();
        online_page_.reset();
        host_.Close();
        Log(outcome == Outcome::kPlay ? "closed, starting the game" : "closed");
        return true;
    }

private:
    Outcome Frame() {
        TrackPlacement();
#ifdef __ANDROID__
        PollAndroidPick();
        PollDriverAnswer();
        PollStorage();
#endif
        PollInstall();
        PollPrompts();
        PollUpdate();
        PollOnline();
        home_page_->Tick(launcher_->page() == PageIndex(PageId::kHome));
        if (launcher_->page() == PageIndex(PageId::kLeaderboards)) home_page_->WarmFaces();
        KeepCheatsOffOnline();
        NormalizeGraphicsCard();
        NormalizeGraphicsSettings();
        NormalizeTextLanguage(settings_, text_languages_);
        RememberLauncherLanguage(settings_, GameLanguageKey());
        localization::SetActiveLanguage(LauncherLanguage());
        if (play_.starting() && ImGui::GetTime() - play_started_ >= kPlayFeedbackSeconds) {
            if (!SeparateGameProcess(config_, settings_)) {
                return Outcome::kPlay;
            }
            SavePlacement(placement_.Flush());
            std::string error;
            if (StartGameProcess(config_, error)) {
                skip_finish_save_ = true;
                game_process_started_ = true;
                return Outcome::kPlay;
            }
            play_.Cancel();
            launcher_->SetStatus(Tr("Could not start the game. ") + TrValue(error), 10.0);
        }
        ImGuiIO& io = ImGui::GetIO();
        if (play_.starting()) {
            io.ClearInputKeys();
            io.ClearInputMouse();
        }
        ImGui::BeginDisabled(play_.starting());
        const trg::Result result = launcher_->Frame();
        ImGui::EndDisabled();
        if (updater_ && result == trg::Result::kNone && !play_.starting()) {
            if (HandleUpdateAction(
                    trg::update::DrawUpdateBanner(updater_->snapshot(), launcher_->config().theme, fonts_))) {
                return Outcome::kQuit;
            }
        }
        if (const std::optional<std::filesystem::path> picked = browser_.Draw(fonts_.regular, fonts_.size, LauncherTheme())) {
            if (browser_save_pick_) {
                save_page_->Picked(*browser_save_pick_, *picked);
            } else {
                StartInstall(Utf8(*picked), browser_install_kind_, false);
            }
        }
        if (!browser_.active()) browser_save_pick_.reset();
        if (play_.starting()) {
            DrawStartingMessage();
        }
        problem_.Draw(fonts_, LauncherTheme());
        switch (result) {
        case trg::Result::kPlay:
            RequestPlay();
            break;
        case trg::Result::kQuit:
            if (!play_.starting() && LauncherQuitAllowed(ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
                if (editor_page_ && editor_page_->dirty()) {
                    launcher_->SetStatus(editor_page_->DirtyReason(), 6.0);
                    GoTo(PageId::kEditor);
                    break;
                }
                return Outcome::kQuit;
            }
            break;
        case trg::Result::kNone:
            break;
        }
        return Outcome::kRunning;
    }

    std::filesystem::path InstallDir() const {
        const std::filesystem::path executable = trg::update::CurrentExecutablePath();
        return executable.has_parent_path() ? executable.parent_path() : std::filesystem::current_path();
    }

    void PollUpdate() {
        if (updater_) {
            updater_->Poll();
        }
    }

    bool HandleUpdateAction(trg::update::UpdateUiAction action) {
        switch (action) {
        case trg::update::UpdateUiAction::kDownload:
            updater_->StartDownload();
            break;
        case trg::update::UpdateUiAction::kRetry:
            if (updater_->RetryNeedsInstall()) {
                if (install_.running() || prompts_.running()) {
                    launcher_->SetStatus("Wait for the current install to finish.", 5.0);
                    break;
                }
                if (!launcher_->Save()) {
                    break;
                }
                SavePlacement(placement_.Flush());
                if (updater_->Retry()) {
                    skip_finish_save_ = true;
                    return true;
                }
            } else {
                updater_->Retry();
            }
            break;
        case trg::update::UpdateUiAction::kRestart:
            if (install_.running() || prompts_.running()) {
                launcher_->SetStatus("Wait for the current install to finish.", 5.0);
                break;
            }
            if (!launcher_->Save()) {
                break;
            }
            SavePlacement(placement_.Flush());
            if (updater_->BeginInstall()) {
                skip_finish_save_ = true;
                return true;
            }
            break;
        case trg::update::UpdateUiAction::kNone:
            break;
        }
        return false;
    }

    // PLAY saves the settings once here, then starts the transition. A failed save keeps the launcher open.
    void RequestPlay() {
        if (play_.starting()) {
            return;
        }
        if (removing_build_ || install_.running() || CopyingPickedFolder() || GameStorageBusy()) {
            launcher_->SetStatus(Tr("Wait for the current game files operation to finish."), 6.0);
            return;
        }
        if (!GameStorageUsable()) {
            launcher_->SetStatus(Tr("Game storage unavailable"), 6.0);
            return;
        }
        Recheck();
        if (files_ == GameFileState::kValid && !GraphicsUsable()) {
            return;
        }
        const bool busy = prompts_.running();
        switch (play_.Request(busy, files_ == GameFileState::kValid, [this] { return launcher_->Save(); })) {
        case PlayRequest::kStarting:
            play_started_ = ImGui::GetTime();
            launcher_->SetStatus("", 0.0);
            Log("settings saved, starting the game");
            Log("saved: Online play %s, Early Story Online %s", OnlinePlayOn() ? "on" : "off",
                settings_.GetBool(kEarlyStoryOnlineKey, false) ? "on" : "off");
            break;
        case PlayRequest::kFilesNotReady:
            launcher_->SetStatus(std::string(StatusTitle(files_)) + Tr(". Install the game files first."), 6.0);
            break;
        case PlayRequest::kBusy:
            launcher_->SetStatus("Wait for the game file changes to finish.", 6.0);
            break;
        case PlayRequest::kSaveFailed:
            Log("could not save the settings");
            break;
        }
    }

    bool GraphicsUsable() {
        if (!config_.check_graphics) {
            return true;
        }
        char cause[320] = "", advice[320] = "";
        if (config_.check_graphics(cause, sizeof(cause), advice, sizeof(advice))) {
            return true;
        }
        problem_.Show(cause, advice);
        Log("this system cannot run the game, staying open");
        return false;
    }

    std::string_view GameLanguageKey() const {
        return ResolveTextLanguage(text_languages_, settings_.Get(kTextLanguageKey, text_languages_.front().key)).key;
    }

    std::string_view LauncherLanguage() const { return LauncherLanguageKey(settings_, GameLanguageKey()); }

    void Recheck() {
        const GameCheck check = CheckAndLog(paths_);
        files_ = check.state;
        build_ = check.build;
        text_languages_ = InstalledTextLanguages(paths_.app0, build_);
        NormalizeTextLanguage(settings_, text_languages_);
    }

    // A build whose executable has no verified render resolution sites runs at its native 16:9 size; a saved custom
    // value is put back to the supported one, as a language the build does not have is.
    void NormalizeGraphicsSettings() {
        if (!RestrictedToNativeResolution(build_)) {
            return;
        }
        if (settings_.Get(kRenderResolutionKey, kNativeResolution) != kNativeResolution) {
            settings_.Set(kRenderResolutionKey, kNativeResolution);
        }
        if (settings_.Get(kAspectRatioKey, kDefaultAspectRatio) != kDefaultAspectRatio) {
            settings_.Set(kAspectRatioKey, kDefaultAspectRatio);
        }
    }

#ifdef __ANDROID__
    static std::string ReadText(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // The game process records its Vulkan device when it starts; the launcher runs no Vulkan of its own, and the
    // system driver it could ask is not the one the game takes.
    void DetectGraphics() {
        driver_.record = android_gpu::Parse(ReadText(UserDir() / "gpu_runtime.txt"));
        const AndroidGpuRecord& record = driver_.record;
        cards_ = GraphicsCards{};
        if (record.known) {
            cards_.state = GraphicsCards::State::kProbed;
            cards_.vulkan = DcpVulkanProbe::Status::Available;
            cards_.names = {record.device};
        }
        gpu_names_ = cards_.names;
        Log("startup: android graphics record %s", record.known ? record.device.c_str() : "none yet");
    }

    // The system picker reaches the one file or folder chosen, without All files access. A folder is copied into the
    // app by the activity first; its progress shows in the Game files row.
    void RequestAndroidPick(InstallSource source, PackageKind kind) {
        android_pick_kind_ = kind;
        RequestAndroidAction(source == InstallSource::kPackage ? AndroidAction::kImportPackage
                                                               : AndroidAction::kImportFolder);
        Log("%s source selected: %s, Android picker", kind == PackageKind::kUpdate ? "update" : "game",
            source == InstallSource::kPackage ? "PKG file" : "extracted folder");
    }

    void PollAndroidPick() {
        AndroidPick pick = TakeAndroidPick();
        android_copy_ = pick.state == AndroidPick::State::kCopying ? pick : AndroidPick{};
        switch (pick.state) {
        case AndroidPick::State::kPackage:
            AnalyzePick(std::make_shared<PickedDescriptor>(pick.fd), {}, 0, 0);
            break;
        case AndroidPick::State::kFolderScanned: AnalyzePick(nullptr, pick.sfo, pick.payload, pick.largest); break;
        case AndroidPick::State::kFolder: StartInstall(pick.path, offered_kind_); break;
        case AndroidPick::State::kFailed:
            Log("Android picker: %s", pick.detail.c_str());
            launcher_->SetStatus(Tr(pick.detail.c_str()), 8.0);
            RemoveFolderCopy();
            EndInstallTarget(false);
            break;
        case AndroidPick::State::kCancelled:
            Log("Android picker: nothing chosen or the copy was cancelled");
            RemoveFolderCopy();
            EndInstallTarget(false);
            break;
        case AndroidPick::State::kNone:
        case AndroidPick::State::kCopying: break;
        }
    }

    std::filesystem::path GameDir() const { return UserDir().parent_path(); }

    GameRoots StorageRoots() const { return android::storage::RootsFor(storage_->location()); }

    // The location, the installed versions and the paths follow the record again (a move, a new choice, a volume).
    void StorageChanged() {
        storage_->Refresh(false);
        paths_ = ActiveBuildPaths(StorageRoots());
        RefreshInstalledVersions();
    }

    void PollStorage() {
        if (storage_->offering() && launcher_->page() != PageIndex(PageId::kPlay)) GoTo(PageId::kPlay);
        PollVolumes();
        if (const std::optional<std::string> id = storage_->TakeMoveRequest()) StartMove(*id);
        if (storage_->TakeLocationChange()) {
            Log("game storage: install again elsewhere while the storage is unavailable");
            reinstall_elsewhere_ = true;
            open_reinstall_menu_ = true;
        }
        if (const std::optional<std::string> id = storage_->TakeRetiredRemoval()) StartRetiredRemoval(*id);
        if (storage_->TakeRetry()) {
            Log("game storage: retry");
            RefreshAndroidVolumes();
            volumes_changed_ = true;
        }
        std::string error;
        const trg::Task::State state = storage_task_.Finish(&error);
        if (state == trg::Task::State::kIdle) return;
        switch (std::exchange(storage_job_, StorageJob::kNone)) {
        case StorageJob::kAnalyze: FinishAnalysis(); break;
        case StorageJob::kMove: FinishMove(); break;
        case StorageJob::kRefresh: StorageChanged(); break;
        case StorageJob::kRemoveRetired:
            Log("game storage: old copy removal %s%s", error.empty() ? "done" : "failed: ", error.c_str());
            launcher_->SetStatus(Tr(error.empty() ? "Old copy removed." : "The old copy could not be removed."), 8.0);
            StorageChanged();
            break;
        case StorageJob::kNone: break;
        }
    }

    // A new listing (storage mounted or removed) is checked once nothing writes to the game files.
    void PollVolumes() {
        uint64_t serial = 0;
        std::string text = AndroidVolumes(&serial);
        if (serial != volumes_serial_) {
            volumes_serial_ = serial;
            volumes_changed_ = true;
        }
        if (!volumes_changed_ || storage_task_.running() || install_.running() || removing_build_ ||
            CopyingPickedFolder() || !folder_root_.empty() || play_.starting() || storage_->offering() ||
            install_target_pending_) {
            return;
        }
        volumes_changed_ = false;
        std::vector<android::storage::Volume> volumes = android::storage::ParseVolumes(text);
        storage_->SetVolumes(volumes);
        storage_job_ = StorageJob::kRefresh;
        storage_task_.Start(Tr("Checking game storage..."), [game_dir = GameDir(), volumes = std::move(volumes)](trg::Task&) {
            android::storage::Refresh(game_dir, volumes, [](const std::string& line) { Log("%s", line.c_str()); });
            return std::string();
        });
    }

    // A picked package or scanned folder is read for the Install Game confirmation; nothing is written yet.
    void AnalyzePick(std::shared_ptr<PickedDescriptor> descriptor, std::string sfo, uint64_t payload, uint64_t largest) {
        const bool folder = !descriptor;
        if (storage_task_.running() || install_.running() || removing_build_ || storage_->offering()) {
            if (folder) CopyAndroidFolder("");
            launcher_->SetStatus(Tr("Finish the current operation before choosing an installation source."), 6.0);
            return;
        }
        install_failure_.clear();
        install_failure_text_.clear();
        offered_descriptor_ = descriptor;
        offered_folder_ = folder;
        offered_kind_ = android_pick_kind_;
        analysis_ = std::make_shared<android::SourceAnalysis>();
        storage_job_ = StorageJob::kAnalyze;
        storage_task_.Start(Tr("Reading the selected game..."),
                            [result = analysis_, descriptor, sfo = std::move(sfo), payload, largest,
                             roots = StorageRoots()](trg::Task&) {
                                if (descriptor) {
                                    *result = android::AnalyzePackage(descriptor->fd, {}, roots);
                                } else {
                                    *result = android::AnalyzeSfo(sfo, roots);
                                    result->payload = payload;
                                    result->largest_file = largest;
                                }
                                return std::string();
                            });
        Log("game storage: reading the selected %s", folder ? "folder" : "package");
    }

    void FinishAnalysis() {
        const std::shared_ptr<android::SourceAnalysis> analysis = std::move(analysis_);
        if (!analysis || !analysis->ok) {
            const std::string error = analysis ? analysis->error : std::string();
            Log("game storage: the selected source cannot be installed: %s", error.c_str());
            install_failure_ = "This game cannot be installed";
            install_failure_text_ = TrValue(error);
            launcher_->SetStatus(Tr("Install failed: ") + std::string(Tr(install_failure_.c_str())), 8.0);
            DropOffer();
            return;
        }
        const android::SourceInfo& info = analysis->info;
        StorageOffer offer;
        offer.title = info.title;
        offer.region = info.build && info.build->region ? info.build->region : "";
        offer.version = info.version.empty() ? info.app_ver : info.version;
        offer.title_id = info.title_id;
        offer.folder = offered_folder_;
        offer.update = info.update;
        offer.installed = analysis->installed;
        offer.base_missing = info.update && !analysis->title_installed;
        offer.need.payload = analysis->payload;
        offer.need.largest_file = analysis->largest_file;
        offer.need.base_bytes = info.update ? analysis->base_bytes : 0;
        offer.need.kind = offered_folder_ ? android::storage::SourceKind::kFolder
                          : info.update   ? android::storage::SourceKind::kUpdate
                                          : android::storage::SourceKind::kPackage;
        Log("game storage: %s, %zu files, %llu MiB, largest file %llu MiB%s", info.title_id.c_str(), analysis->files,
            static_cast<unsigned long long>(analysis->payload >> 20),
            static_cast<unsigned long long>(analysis->largest_file >> 20), analysis->installed ? ", installed" : "");
        storage_->Offer(offer);
        GoTo(PageId::kPlay);
    }

    void DropOffer() {
        if (offered_folder_) CopyAndroidFolder("");
        offered_descriptor_.reset();
        offered_folder_ = false;
        reinstall_elsewhere_ = false;
    }

    void ConfirmOffer(StorageDecision decision, const std::string& volume_id) {
        if (decision == StorageDecision::kCancel) {
            Log("game storage: installation cancelled before anything was written");
            DropOffer();
            return;
        }
        install_roots_.reset();
        if (decision == StorageDecision::kInstall && !BeginInstallTarget(volume_id)) {
            DropOffer();
            return;
        }
        reinstall_elsewhere_ = false;
        const GameRoots roots = install_roots_ ? *install_roots_ : StorageRoots();
        if (offered_folder_) {
            offered_folder_ = false;
            folder_root_ = roots.prepared.parent_path();
            CopyAndroidFolder(Utf8(folder_root_));
            return;
        }
        StartInstall(Tr("Selected package"), offered_kind_, false, std::move(offered_descriptor_));
    }

    void StartRetiredRemoval(const std::string& storage_id) {
        if (storage_task_.running() || install_.running() || removing_build_ || CopyingPickedFolder()) return;
        storage_job_ = StorageJob::kRemoveRetired;
        storage_task_.Start(Tr("Removing the old copy..."),
                            [game_dir = GameDir(), volumes = storage_->volumes(), storage_id](trg::Task&) {
                                std::string error;
                                return android::storage::RemoveRetired(game_dir, volumes, storage_id, error)
                                           ? std::string()
                                           : (error.empty() ? std::string("failed") : error);
                            });
    }

    // The confirmed location; a new one is only a target until the installation there is complete and validated.
    bool BeginInstallTarget(const std::string& volume_id) {
        if (storage_task_.running()) {
            launcher_->SetStatus(Tr("Finish the current operation before choosing an installation source."), 6.0);
            return false;
        }
        const std::vector<android::storage::Volume> volumes = storage_->volumes();
        const android::storage::Volume* volume = android::storage::FindVolume(volumes, volume_id);
        std::string error = "the storage is not listed";
        std::optional<android::storage::InstallTarget> target;
        if (volume) target = android::storage::BeginInstall(GameDir(), volumes, *volume, error);
        if (!target) {
            Log("game storage: cannot install to %s: %s",
                volume ? android::storage::LogName(volume->kind, volume->id).c_str() : "<game-storage>", error.c_str());
            launcher_->SetStatus(Tr("The selected storage cannot be used."), 8.0);
            return false;
        }
        install_target_pending_ = target->pending;
        if (target->pending) install_roots_ = android::storage::RootsFor(target->location);
        Log("game storage: installing to %s%s", android::storage::LogName(volume->kind, volume->id).c_str(),
            target->pending ? " (activated once the installation is complete)" : "");
        return true;
    }

    // Commits the target after a validated install, or drops it; the active location changes only on success.
    void EndInstallTarget(bool installed) {
        install_roots_.reset();
        if (!std::exchange(install_target_pending_, false)) return;
        const auto log = [](const std::string& line) { Log("%s", line.c_str()); };
        std::string error;
        if (installed && android::storage::CommitInstall(GameDir(), storage_->volumes(), error)) {
            Log("game storage: new location activated");
        } else {
            if (installed) Log("game storage: the new location could not be activated: %s", error.c_str());
            android::storage::AbortInstall(GameDir(), storage_->volumes(), log);
        }
        StorageChanged();
    }

    // The folder copied into the app for an installation; the installer has linked or copied what it needs.
    void RemoveFolderCopy() {
        if (folder_root_.empty()) return;
        std::string error;
        if (!android::storage::RemoveManagedChild(folder_root_, folder_root_ / android::storage::kSourceCopy,
                                                  android::storage::kSourceCopy, error)) {
            Log("game storage: the folder copy stays until the next start: %s", error.c_str());
        }
        folder_root_.clear();
    }

    void StartMove(const std::string& volume_id) {
        if (storage_task_.running() || install_.running() || removing_build_ || CopyingPickedFolder()) return;
        const std::vector<android::storage::Volume> volumes = storage_->volumes();
        const android::storage::Volume* target = android::storage::FindVolume(volumes, volume_id);
        if (!target) return;
        move_result_ = std::make_shared<android::storage::MoveResult>();
        move_meter_.stage = static_cast<int>(android::storage::MoveStage::kPreparing);
        move_meter_.done = 0;
        move_meter_.total = 0;
        storage_job_ = StorageJob::kMove;
        SetAndroidBusy(true);
        storage_task_.Start(Tr("Preparing the move"), [result = move_result_, meter = &move_meter_, game_dir = GameDir(),
                                                        volumes, to = *target](trg::Task& task) {
            android::storage::MoveObserver observer;
            observer.progress = [&task, meter](android::storage::MoveStage stage, uint64_t done, uint64_t total) {
                meter->stage = static_cast<int>(stage);
                meter->done = done;
                meter->total = total;
                return !task.cancelled();
            };
            observer.log = [](const std::string& line) { Log("%s", line.c_str()); };
            *result = android::storage::MoveInstallation(game_dir, volumes, to, observer);
            return result->ok() ? std::string() : result->detail;
        });
    }

    void FinishMove() {
        SetAndroidBusy(false);
        const std::shared_ptr<android::storage::MoveResult> result = std::move(move_result_);
        StorageChanged();
        if (!result) return;
        using android::storage::MoveStatus;
        const char* text = "The move failed. The game stays where it was.";
        switch (result->status) {
        case MoveStatus::kMoved: text = "Game installation moved."; break;
        case MoveStatus::kCleanupPending:
            text = "Game installation moved. The old copy is removed when its storage is available.";
            break;
        case MoveStatus::kCancelled: text = "Move cancelled. The game stays where it was."; break;
        case MoveStatus::kNoSpace: text = "Not enough free space on the destination. The game stays where it was."; break;
        case MoveStatus::kFileTooLarge:
            text = "The destination cannot hold a game file of 4 GB or more (FAT32). The game stays where it was.";
            break;
        case MoveStatus::kStorageUnavailable: text = "The storage became unavailable. The game stays where it was."; break;
        case MoveStatus::kBusy: text = "Finish the current operation before moving the game."; break;
        case MoveStatus::kFailed: break;
        }
        Log("game storage: move finished: %s%s%s", text, result->detail.empty() ? "" : " ", result->detail.c_str());
        launcher_->SetStatus(Tr(text), 8.0);
    }

    // The Game files row while the storage task runs; false when it does not.
    bool StorageProgress(trg::Ui& ui) {
        if (!storage_task_.running()) return false;
        if (storage_job_ == StorageJob::kMove) {
            if (storage_->MoveProgress(ui, move_meter_, ImGui::GetTime())) {
                Log("game storage: move cancel requested");
                storage_task_.Cancel();
            }
            return true;
        }
        ImGui::ProgressBar(-static_cast<float>(ImGui::GetTime()), ImVec2(-FLT_MIN, 0), storage_task_.label().c_str());
        return true;
    }

    bool AndroidCopyProgress() {
        if (android_copy_.state != AndroidPick::State::kCopying) {
            return false;
        }
        const float fraction =
            android_copy_.total > 0 ? float(double(android_copy_.done) / double(android_copy_.total)) : 0.0f;
        const float cancel_width = ImGui::CalcTextSize(Tr("Cancel")).x + ImGui::GetStyle().FramePadding.x * 4.0f;
        // No total yet: the folder is still being listed for the Install Game confirmation.
        ImGui::ProgressBar(android_copy_.total > 0 ? fraction : -static_cast<float>(ImGui::GetTime()),
                           ImVec2(-(cancel_width + ImGui::GetStyle().ItemSpacing.x), 0),
                           android_copy_.total > 0 ? Tr("Copying the selected folder into the app...")
                                                   : Tr("Reading the selected folder..."));
        ImGui::SameLine();
        if (ImGui::Button(Tr("Cancel"), ImVec2(-FLT_MIN, 0))) {
            CancelAndroidPick();
        }
        return true;
    }

    // About: what the game ran on at its last start, recorded by the game process.
    void AndroidDeviceRows(trg::Ui& ui) {
        const AndroidGpuRecord& record = driver_.record;
        ui.Heading("Graphics at the last game start");
        const std::string ran = android_gpu::RanOn(record);
        const std::string gpu = android_driver::PhysicalGpu(driver_.gl_renderer, driver_.device);
        std::vector<std::pair<std::string, std::string>> rows = {
            {"Graphics card", gpu.empty() ? Tr("Unknown") : gpu},
            {"Vulkan driver", ran.empty() ? Tr("Not started yet") : ran},
            {"Vulkan version", driver_.LastVulkanVersion()}};
        if (!driver_.catalog.soc.empty()) rows.push_back({"SoC", driver_.catalog.soc});
        if (driver_.device.api_level > 0) {
            rows.push_back({"Android", driver_.AndroidName() + " (API " + std::to_string(driver_.device.api_level) + ")"});
        }
        if (record.known) {
            if (!record.driver_request.empty()) {
                rows.push_back({"Requested driver", android_gpu::ConfiguredLabel(record.driver_request)});
            }
            if (!record.driver_family.empty()) {
                rows.push_back({"Driver family", android_driver::FamilyName(record.driver_family)});
            }
            if (!record.version.empty()) rows.push_back({"Driver version", record.version});
            if (!record.driver_memory_mode.empty()) {
                rows.push_back({"GPU memory mode", record.driver_memory_mode == "gmem" ? "GMEM" : "SYSMEM"});
            }
            if (const android_driver::Entry* entry = driver_.DriverOfKey(record.driver_key)) {
                rows.push_back({"Driver origin", entry->Imported() ? "Imported" : "Bundled"});
                rows.push_back({"Package SHA-256", entry->sha.substr(0, 16)});
            }
            if (!record.profile.empty()) rows.push_back({"Renderer profile", record.profile});
            if (record.driver_recovery || (record.driver_family == "system" &&
                                                 !record.driver_request.empty() &&
                                                 record.driver_request != "system")) {
                rows.push_back({"Fallback reason", record.driver_reason});
            }
            if (!record.missing.empty()) rows.push_back({"Missing features", record.missing});
        }
        ui.InfoGrid(rows);
    }

    // The app lists the drivers and applies every change; the native policy in this process says what the next game
    // start loads.
    void PollDriverAnswer() {
        driver_.Poll(ImGui::GetTime());
        const DriverAnswer answer = TakeDriverAnswer();
        if (!answer.ready) return;
        const bool listed = driver_.Receive(answer.ok, answer.catalog, answer.message);
        const AndroidDriverFacts facts = AndroidDriverPolicyFacts();
        android_driver::Device& device = driver_.device;
        device = {facts.api_level, facts.kgsl, facts.chip_id, facts.mali, facts.drm_render_node, facts.page_size,
                  driver_.catalog.gpu};
        if (device.gpu.name.empty()) device.gpu = {facts.gpu_vendor_id, facts.gpu_device_id, facts.gpu_name};
        android_driver::IdentifyMali(device, facts.gl_renderer);
        driver_.gl_renderer = facts.gl_renderer;
        driver_.android_release = facts.android_release;
        driver_.next = android_driver::ParseNext(facts.next);
        if (listed && !driver_.catalog.imported_id.empty()) driver_.OfferImported();
        if (!answer.message.empty()) {
            Log("GPU driver: %s", answer.message.c_str());
            launcher_->SetStatus(TrValue(answer.message), 8.0);
        }
    }

    // Play's shortcut to the section at the top of Display.
    void GpuDriverShortcut(trg::Ui& ui) {
        driver_.Shortcut(ui, [this] {
            driver_.FocusSelector();
            GoTo(PageId::kDisplay);
        });
    }

    void GpuDriverRows(trg::Ui& ui) {
        driver_.Rows(ui);
    }

    void AndroidRenderingRows(trg::Ui& ui) {
        ui.Combo("Quad Rendering", kQuadRenderingHelp, kQuadListRouteKey, "default",
                 {{"default", "Default"}, {"tessellation", "Tessellation"}, {"geometry", "Geometry Shader"},
                  {"triangles", "Indexed Triangles (Experimental)"}});
        // API level 0: no driver answer yet; the game checks the API itself.
        const int api_level = driver_.device.api_level;
        const bool hints_available = api_level == 0 || api_level >= 33;
        ImGui::BeginDisabled(!hints_available);
        ui.Toggle("Android Performance Hints", hints_available ? kPerformanceHintsHelp : kPerformanceHintsUnavailableHelp,
                  kAndroidPerformanceHintsKey, false, "Off", "On");
        ImGui::EndDisabled();
    }
#else
    void DetectGraphics() {
        dcp_startup_phase("launcher graphics card detection");
        cards_ = DetectGraphicsCards(
            SoftwareRecovery(config_), UserDir() / kGpuProbeMarker, [] { Log("startup: vulkan probe starting"); std::fflush(nullptr); },
            [] {
                DcpGpuProbe probe;
                dcp_gpu_probe(&probe);
                return probe;
            });
        gpu_names_ = cards_.names;
        switch (cards_.state) {
        case GraphicsCards::State::kSkipped: Log("startup: vulkan probe skipped, software recovery mode"); break;
        case GraphicsCards::State::kInterrupted: Log("startup: vulkan probe skipped, the last one did not finish (%s)", kGpuProbeMarker); break;
        case GraphicsCards::State::kProbed:
            Log("startup: gpu enumeration %zu usable card(s)", cards_.names.size());
            break;
        case GraphicsCards::State::kNotAsked: break;
        }
        dcp_startup_phase("launcher running");
    }
#endif

    void NormalizeGraphicsCard() {
        const std::string current = settings_.Get(kGraphicsCardKey);
        const int found = DcpGraphics::ResolveGpuByName(gpu_names_, current);
        if (found >= 0 && gpu_names_[found] != current) {
            settings_.Set(kGraphicsCardKey, gpu_names_[found]);
        }
    }

    PromptStyle InstalledPrompts() const {
        return build_ ? InstalledPromptStyle(paths_.app0, *build_, XboxPromptsPatch()) : PromptStyle::kPlayStation;
    }

    void TrackPlacement() {
        const auto state = host_.State();
        if (!state) {
            return;
        }
        placement_.Observe(*state, host_.Fullscreen(), ImGui::GetTime());
        SavePlacement(placement_.TakeSettled(ImGui::GetTime()));
    }

    void SavePlacement(const std::optional<WindowPlacement>& placement) {
        if (placement && !settings_.SaveNow(PlacementValues(*placement))) {
            Log("could not save the launcher window placement");
        }
    }

    void DrawStartingMessage() {
        const char* text = Tr("Settings saved. Starting game...");
        ImGui::PushFont(fonts_.semibold, fonts_.size * 1.5f);
        const float size = ImGui::GetFontSize();
        const ImVec2 text_size = ImGui::CalcTextSize(text);
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const ImVec2 pos(viewport->Pos.x + (viewport->Size.x - text_size.x) * 0.5f,
                         viewport->Pos.y + (viewport->Size.y - text_size.y) * 0.5f);
        ImGui::GetForegroundDrawList()->AddText(ImGui::GetFont(), size, pos, ImGui::GetColorU32(kAccent), text);
        ImGui::PopFont();
    }

    trg::LauncherConfig MakeConfig() {
        trg::LauncherConfig c;
        c.settings = &settings_;
        c.save_on_play = false;
        c.theme = LauncherTheme();
#ifdef __ANDROID__
        c.hints.clear();
        c.mobile = MobileNavigation();
#else
        c.hints = "Enter  Play     Alt+F4  Quit     Ctrl+S  Save";
#endif
        c.fonts = fonts_;
        c.branding.title = "DRAGON'S CROWN PRO";
        c.branding.fade_into_page = false;
        c.branding.subtitle_color = kAccent;
        c.branding.subtitle_segments = {
#ifdef __ANDROID__
            {"ANDROID PORT   \xC2\xB7   ", ""},
#else
            {"PC PORT   \xC2\xB7   ", ""},
#endif
            {"v" DCP_PORT_VERSION "   \xC2\xB7   ", ""},
            {"BY SAULOB", kAuthorUrl},
        };
        c.branding.background = LauncherHeader([this](int width, int height) { return HeaderArtTexture(width, height); },
                                               header_art_aspect_);
        c.sponsor = {"Sponsor on GitHub", kSponsorUrl, sponsor_icon_};
        c.note = "Save keeps the launcher settings. Play saves them and starts the game.";
        for (const PageId page : kPageOrder) {
            c.pages.push_back(MakePage(page));
            c.pages.back().icon = [this, page](int pixels) { return PageIconTexture(page, pixels); };
        }
        c.can_play = [this] {
            if (install_.running()) {
                return trg::PlayCheck{false, "Wait for the installation to finish.", PageIndex(PageId::kPlay)};
            }
            if (prompts_.running()) {
                return trg::PlayCheck{false, "Wait for the game file changes to finish.", PageIndex(PageId::kPlay)};
            }
            if (files_ != GameFileState::kValid) {
                return trg::PlayCheck{false, "The game files are not ready: see the Play page.", PageIndex(PageId::kPlay)};
            }
            if (online_page_ && online_page_->PlayNeedsTest(settings_)) {
                if (play_attempts_.Pressed(ImGui::GetFrameCount())) online_page_->PointToConnectionTest();
                const auto online = std::find(std::begin(kPageOrder), std::end(kPageOrder), PageId::kOnline);
                return trg::PlayCheck{false, kConnectionTestRequired, static_cast<int>(online - std::begin(kPageOrder))};
            }
            if (editor_page_ && editor_page_->dirty()) {
                const auto editor = std::find(std::begin(kPageOrder), std::end(kPageOrder), PageId::kEditor);
                return trg::PlayCheck{false, editor_page_->DirtyReason(),
                                      static_cast<int>(editor - std::begin(kPageOrder))};
            }
            return trg::PlayCheck{};
        };
        return c;
    }

    ImTextureID HeaderArtTexture(int width, int height) {
        if (width != header_art_width_ || height != header_art_height_) {
            header_art_width_ = width;
            header_art_height_ = height;
            host_.DestroyTexture(header_art_);
            const std::vector<uint8_t> rgba = ScaleArtRgba(header_art_image_.rgba.data(), header_art_image_.width,
                                                           header_art_image_.height, width, height);
            header_art_ = rgba.empty() ? ImTextureID{} : host_.CreateTexture(rgba.data(), width, height);
        }
        return header_art_;
    }

    ImTextureID HomeArtTexture(int width, int height) {
        if (width != home_art_width_ || height != home_art_height_) {
            home_art_width_ = width;
            home_art_height_ = height;
            host_.DestroyTexture(home_art_);
            const std::vector<uint8_t> rgba = home::RenderHomeBackground(home_art_image_.rgba.data(), home_art_image_.width,
                                                                         home_art_image_.height, width, height);
            home_art_ = rgba.empty() ? ImTextureID{} : host_.CreateTexture(rgba.data(), width, height);
        }
        return home_art_;
    }

    void DrawHomeBackdrop(ImDrawList* draw, ImVec2 min, ImVec2 max) {
        const float framebuffer = std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f);
        const ImTextureID texture = HomeArtTexture(static_cast<int>((max.x - min.x) * framebuffer + 0.5f),
                                                   static_cast<int>((max.y - min.y) * framebuffer + 0.5f));
        if (texture == ImTextureID{}) {
            return;
        }
        const float rounding = ImGui::GetStyle().ChildRounding;
        const std::vector<HeaderArtStrip> strips = SplitHeaderArt({min.x, min.y, max.x, max.y});
        for (size_t i = 0; i < strips.size(); ++i) {
            ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
            if (i == 0) corners = ImDrawFlags_RoundCornersLeft;
            if (i + 1 == strips.size()) corners = corners == ImDrawFlags_RoundCornersLeft ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersRight;
            draw->AddImageRounded(ImTextureRef(texture), ImVec2(strips[i].min_x, min.y), ImVec2(strips[i].max_x, max.y),
                                  ImVec2(strips[i].min_u, 0.0f), ImVec2(strips[i].max_u, 1.0f), IM_COL32_WHITE, rounding, corners);
        }
    }

    ImTextureID PageIconTexture(PageId page, int pixels) {
        const auto [icon, is_new] = page_icons_.try_emplace({page, pixels});
        if (is_new) {
            const std::vector<uint8_t> rgba = RenderPageIcon(page, pixels);
            if (!rgba.empty()) {
                icon->second = host_.CreateTexture(rgba.data(), pixels, pixels);
            }
            if (icon->second == ImTextureID{}) {
                Log("sidebar icon unavailable: page %d at %d px", static_cast<int>(page), pixels);
            }
        }
        return icon->second;
    }

    ImTextureID FileIconTexture(const FileIconAsset& asset, int pixels) {
        const std::string key = std::string(asset.file) + (asset.shapes ? std::string("#") + asset.shapes : std::string()) +
                                (asset.original_colors ? "!" : "");
        const auto [icon, is_new] = file_icons_.try_emplace({key, pixels});
        if (is_new) {
            const std::vector<uint8_t> rgba = RenderFileIcon(asset, pixels);
            if (!rgba.empty()) {
                icon->second = host_.CreateTexture(rgba.data(), pixels, pixels);
            }
        }
        return icon->second;
    }

    trg::Page MakePage(PageId page) {
        const std::string name(PageName(page));
        switch (page) {
        case PageId::kHome: {
            trg::Page home{name, "Dragon's Crown Pro PC in numbers", [this](trg::Ui& ui) { home_page_->Draw(ui); }, nullptr,
                           nullptr};
            home.backdrop = [this](ImDrawList* draw, ImVec2 min, ImVec2 max, float) { DrawHomeBackdrop(draw, min, max); };
            return home;
        }
        case PageId::kPlay:
            return {name, "Check the game files and start playing.", [this](trg::Ui& ui) { PagePlay(ui); },
                    [this] { return files_ != GameFileState::kValid; }, nullptr};
        case PageId::kDisplay:
            return {name, "Window, monitor, scaling and presentation.", [this](trg::Ui& ui) { PageDisplay(ui); },
                    nullptr, nullptr};
        case PageId::kGraphics:
            return {name, "Resolution, anti-aliasing and texture filtering.", [this](trg::Ui& ui) { PageGraphics(ui); },
                    nullptr, nullptr};
        case PageId::kGameplay:
            return {name, "Frame rate readouts.", [this](trg::Ui& ui) { PageGameplay(ui); }, nullptr, nullptr};
        case PageId::kCheats:
            return {name, cheats::kLauncherPageSubtitle, [this](trg::Ui& ui) { PageCheats(ui); }, nullptr, nullptr};
        case PageId::kControls:
            return {name, "Controller and keyboard.", [this](trg::Ui& ui) { PageControls(ui); }, nullptr, nullptr};
        case PageId::kOnline:
            return {name, "Play with others over the Internet: friends and the connection test.",
                    [this](trg::Ui& ui) { PageOnline(ui); }, nullptr,
                    [this] { return online_page_ ? static_cast<int>(online_page_->PendingRequests()) : 0; }};
        case PageId::kLeaderboards:
            return {name, "Compete with adventurers around the world", [this](trg::Ui& ui) { leaderboard_page_->Draw(ui); },
                    nullptr, nullptr};
        case PageId::kTrophies:
            return {name, "Your trophies on this PC.", [this](trg::Ui& ui) { PageTrophies(ui); }, nullptr, nullptr};
        case PageId::kSave:
            return {name, "Your SAVE0.DAT files: overview, backups, export, import and restore.",
                    [this](trg::Ui& ui) { PageSave(ui); }, nullptr, nullptr};
        case PageId::kEditor:
            return {name, "Characters, appearance and inventory.", [this](trg::Ui& ui) { PageEditor(ui); }, nullptr,
                    nullptr};
        case PageId::kBugReport:
            return {name, "Report a problem and send it with one game log.", [this](trg::Ui& ui) { PageBugReport(ui); },
                    [this] { return incident_page_->HasReportUpdates(); }, nullptr};
        case PageId::kAbout:
            return {name, "This port, and where your files and settings live.", [this](trg::Ui& ui) { PageAbout(ui); },
                    nullptr, nullptr};
        }
        return {};
    }

    void PagePlay(trg::Ui& ui) {
        const bool ready = files_ == GameFileState::kValid;
        const std::string title = ready && build_ ? std::string(StatusTitle(files_)) + " \xC2\xB7 " + build_->label
                                                  : StatusTitle(files_);
        const std::string detail = ready && build_ ? BuildMetadataText(*build_) : StatusDetail(files_);
#ifdef __ANDROID__
        if (!storage_->available()) {
            storage_->UnavailableCard(ui);
        } else
#endif
            ui.StatusCard(ready ? trg::Status::kReady : trg::Status::kAttention, title.c_str(), detail.c_str());
        if (!install_failure_.empty()) {
            ui.Spacer(4);
            ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
            ImGui::TextUnformatted(Tr(install_failure_.c_str()));
            ImGui::PopStyleColor();
            ui.Help(install_failure_text_.c_str());
            ui.Spacer(4);
        }
        if (ready && online_page_->PlayNeedsTest(settings_)) {
            ui.Spacer(4);
            ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
            ImGui::TextWrapped("%s", Tr(kConnectionTestRequired));
            ImGui::PopStyleColor();
            ui.Spacer(4);
        }
#ifdef __ANDROID__
        GpuDriverShortcut(ui);
#endif
        ui.Row("Game files");
        if (removing_build_) {
            ImGui::ProgressBar(-static_cast<float>(ImGui::GetTime()), ImVec2(-FLT_MIN, 0),
                               Tr("Removing installed version..."));
#ifdef __ANDROID__
        } else if (AndroidCopyProgress()) {
        } else if (StorageProgress(ui)) {
#endif
        } else if (!ui.TaskProgress(install_)) {
            ImGui::BeginDisabled(!GameStorageUsable());
            bool clicked = ready ? ImGui::Button(Tr("Reinstall game..."), ImVec2(-FLT_MIN, 0))
                                 : ui.AccentButton("Install game...");
            ImGui::EndDisabled();
#ifdef __ANDROID__
            clicked = std::exchange(open_reinstall_menu_, false) || clicked;
#endif
            const InstallSourceDialog dialog{MobileDialogStyleFor(ui.theme(), ui.fonts(), ui.scale()), ready};
            if (const auto source = InstallSourceMenu(clicked, PackageKind::kBase, kMobileDialogs ? &dialog : nullptr)) {
                BrowseAndInstall(*source);
            }
        }
        ui.EndRows();
        ui.Help(GameFilesHelp().c_str());

        ui.Row("Install update");
        if (removing_build_ || !ui.TaskProgress(install_)) {
            ImGui::BeginDisabled(removing_build_ || !ready || BuildPinned() || CopyingPickedFolder() || GameStorageBusy() ||
                                 !GameStorageUsable());
            const bool clicked = ImGui::Button(Tr("Install update..."), ImVec2(-FLT_MIN, 0));
            ImGui::EndDisabled();
            const InstallSourceDialog dialog{MobileDialogStyleFor(ui.theme(), ui.fonts(), ui.scale()), false};
            if (const auto source = InstallSourceMenu(clicked, PackageKind::kUpdate, kMobileDialogs ? &dialog : nullptr)) {
                BrowseAndInstall(*source);
            }
        }
        ui.EndRows();

        if (!replace_source_.empty() && !install_.running()) {
            const std::string question =
                std::string(Tr("Replace the complete package with this update?")) + "\n\n" +
                Tr("The complete package folder is replaced by the base game with this update laid over it, so "
                   "the update can be removed later. The complete package stays in place until the new "
                   "installation is ready and checked.") +
                "\n" + Tr("Saves, settings and DLC are kept.");
            if (ui.ConfirmRow("Complete package",
                              "This version is installed from a complete package. It can be replaced by the base "
                              "game with this update laid over it.",
                              "Replace with update...", question.c_str(), "Replace")) {
                StartInstall(replace_source_, PackageKind::kUpdate, true, replace_descriptor_);
            }
        }

        InstalledVersionRows(ui);
#ifdef __ANDROID__
        ui.Spacer(4);
        storage_->Rows(ui, GameStorageBusy() || install_.running() || removing_build_ || CopyingPickedFolder());
        std::string volume_id;
        if (const StorageDecision decision = storage_->InstallDialog(ui, volume_id); decision != StorageDecision::kNone) {
            ConfirmOffer(decision, volume_id);
        }
#endif

        ui.Toggle("Show this launcher", kShowLauncherHelp, kShowLauncherKey, true, "Off", "On");
        ui.EndRows();
    }

    // The desktop's chooser (Windows' own, zenity or kdialog) unless there is none or DCP_FILE_CHOOSER=builtin.
    static bool UseBuiltInChooser() {
#ifdef _WIN32
        return false;
#elif defined(__ANDROID__)
        return true;
#else
        const std::string_view preference = FileChooserPreference();
        if (preference != "") {
            return preference == "builtin";
        }
        return std::system("command -v zenity >/dev/null 2>&1 || command -v kdialog >/dev/null 2>&1") != 0;
#endif
    }

    void BrowseAndInstall(InstallSelection selection) {
        const auto [source, kind] = selection;
        if (install_.running() || browser_.active() || prompts_.running() || BuildPinned()) {
            launcher_->SetStatus(Tr("Finish the current operation before choosing an installation source."), 6.0);
            return;
        }
#ifdef __ANDROID__
        if (CopyingPickedFolder() || GameStorageBusy() || storage_->offering() || removing_build_) {
            launcher_->SetStatus(Tr("Finish the current operation before choosing an installation source."), 6.0);
            return;
        }
        if (!GameStorageUsable() && !(reinstall_elsewhere_ && kind == PackageKind::kBase)) {
            launcher_->SetStatus(Tr("Game storage unavailable"), 6.0);
            return;
        }
        RequestAndroidPick(source, kind);
        return;
#endif
        const bool update = kind == PackageKind::kUpdate;
        if (update) {
            Log("update source selected: %s", source == InstallSource::kPackage ? "PKG file" : "extracted folder");
        }
        if (UseBuiltInChooser()) {
            browser_save_pick_.reset();
            browser_install_kind_ = kind;
            const char* hint = update && source == InstallSource::kFolder
                                   ? "Open the update folder with eboot.bin and sce_sys, then select it."
                                   : "";
            browser_.Open(paths_.app0.parent_path().parent_path().parent_path(), source,
                          update ? InstallSourceTitle(source, kind) : "", hint);
            return;
        }
        SourceChoosers choosers;
        choosers.file = [](const std::string& title, const std::vector<trg::FileFilter>& filters) {
            return trg::BrowseForFile(title, filters);
        };
        choosers.folder = [](const std::string& title) { return trg::BrowseForFolder(title); };
        StartInstall(ChooseInstallSource(source, choosers, kind), kind);
    }

    // Every import accepts a .DAT of any name (SAVE0.DAT, a renamed save, a launcher backup), a folder or an archive; the
    // content decides whether it is a save. Native choosers where the desktop has them, the launcher's own elsewhere.
    void ChooseForSavePage(SavePick pick) {
        if (browser_.active() || install_.running() || !save_page_) {
            return;
        }
        const bool exporting = pick == SavePick::kExportFolder;
        const bool ps3 = pick == SavePick::kImportPs3File || pick == SavePick::kImportPs3Folder;
        const bool backup = pick == SavePick::kImportBackupFile;
        const bool file = pick == SavePick::kImportPs4File || pick == SavePick::kImportPs3File || backup;
        const ImportMode mode = backup ? ImportMode::kBackup : ps3 ? ImportMode::kPs3 : ImportMode::kPs4;
        const char* folder_title = exporting ? "Choose the folder to export SAVE0.DAT to"
                                   : ps3     ? "Choose the PS3 save folder containing SAVE0.DAT"
                                             : "Choose the folder holding SAVE0.DAT";
        const char* file_title = backup ? "Choose a backup to import"
                                 : ps3  ? "Choose a PS3 save ZIP or decrypted SAVE0.DAT"
                                        : "Choose a SAVE0.DAT or an archive of a PS4 save";
        // A backup starts in the launcher's backup folder; a backup copied from elsewhere can be reached from there.
        std::filesystem::path start;
        if (backup) {
            std::error_code ec;
            start = BackupFolder(UserDir());
            std::filesystem::create_directories(start, ec);
        }
        if (UseBuiltInChooser()) {
            browser_save_pick_ = pick;
            if (file) {
                browser_.OpenFiles(backup ? start : UserDir(), ImportChooserExtensions(mode), file_title,
                                   "Choose the file. Controller: D-pad to move, A to choose, B to cancel.");
                return;
            }
            browser_.Open(UserDir(), InstallSource::kFolder, folder_title,
                          ps3 ? "For an encrypted save, keep the matching PARAM.PFD in the same folder as SAVE0.DAT."
                              : "Open the folder, then select it. Controller: D-pad to move, A to open, B to cancel.");
            return;
        }
        std::string picked;
        if (file) {
#ifdef _WIN32
            constexpr ChooserPlatform kPlatform = ChooserPlatform::kWindows;
#else
            constexpr ChooserPlatform kPlatform = ChooserPlatform::kLinux;
#endif
            std::vector<trg::FileFilter> filters;
            for (const auto& [name, patterns] : ImportChooserFilters(mode, kPlatform)) filters.push_back({Tr(name), patterns});
            picked = trg::BrowseForFile(Tr(file_title), filters, start.empty() ? std::string() : Utf8(start));
        } else {
            picked = trg::BrowseForFolder(Tr(folder_title));
        }
        if (!picked.empty()) {
            save_page_->Picked(pick, PathFromUtf8(picked));
        }
    }

    static int PageIndex(PageId page) {
        const auto found = std::find(std::begin(kPageOrder), std::end(kPageOrder), page);
        return found == std::end(kPageOrder) ? -1 : static_cast<int>(found - std::begin(kPageOrder));
    }

    void GoTo(PageId page) {
        if (const int index = PageIndex(page); index >= 0) {
            launcher_->GoToPage(index);
        }
    }

    void OpenOnline(OnlineTab tab) {
        online_page_->ShowTab(tab);
        GoTo(PageId::kOnline);
    }

    // Android: the installation's storage is present and holds it. Always true on the desktop.
    bool GameStorageUsable() const {
#ifdef __ANDROID__
        return !storage_ || storage_->available();
#else
        return true;
#endif
    }

    bool GameStorageBusy() const {
#ifdef __ANDROID__
        return storage_task_.running();
#else
        return false;
#endif
    }

    bool CopyingPickedFolder() const {
#ifdef __ANDROID__
        return android_copy_.state == AndroidPick::State::kCopying;
#else
        return false;
#endif
    }

    // A test instance keeps its DCP_GAME_BUILD: installing or activating another build would move the active build
    // of every other instance.
    bool BuildPinned() const {
        const char* pinned = std::getenv(kPinnedBuildVariable);
        if (!pinned || !*pinned) {
            return false;
        }
        Log("game build pinned by %s=%s: package selection is off", kPinnedBuildVariable, pinned);
        return true;
    }

    void StartInstall(const std::string& picked, PackageKind kind = PackageKind::kBase,
                      bool replace_complete_package = false, std::shared_ptr<PickedDescriptor> descriptor = {}) {
        if (picked.empty() || install_.running() || prompts_.running() || BuildPinned()) {
#ifdef __ANDROID__
            if (!install_.running()) EndInstallTarget(false);
#endif
            return;
        }
        install_failure_.clear();
        install_failure_text_.clear();
        replace_source_.clear();
        replace_descriptor_.reset();
        install_source_ = picked;
        install_descriptor_ = descriptor;
        install_kind_ = kind;
        outcome_ = std::make_shared<InstallResult>();
        const bool started = install_.Start(
            kInstallStartLabel,
            [outcome = outcome_, source = PathFromUtf8(picked), roots = InstallRoots(),
             replace = files_ == GameFileState::kValid, kind, replace_complete_package, descriptor](trg::Task& task) {
                InstallHooks hooks;
                hooks.replace_active = replace;
                hooks.replace_complete_package = replace_complete_package;
                hooks.expected = kind;
                hooks.phase = [&task](const char* text) {
                    task.SetLabel(text);
                    task.Progress(0, 0);
                };
                hooks.progress = [&task](uint64_t done, uint64_t total) {
                    task.Progress(static_cast<long long>(done), static_cast<long long>(total));
                    return !task.cancelled();
                };
#ifndef _WIN32
                if (descriptor) {
                    *outcome = InstallPackageDescriptor(descriptor->fd, Utf8(source), roots, hooks);
                } else
#endif
                {
                    *outcome = InstallGame(source, roots, hooks);
                }
                return outcome->ok() ? std::string() : std::string(DescribeInstall(outcome->status).title);
            });
        if (started) {
            Log("%s from %s%s", kind == PackageKind::kUpdate ? "installing an update" : "installing the game",
                picked.c_str(), replace_complete_package ? ", replacing the installed complete package" : "");
#ifdef __ANDROID__
            SetAndroidBusy(true);
        } else {
            EndInstallTarget(false);
#endif
        }
    }

    GameRoots InstallRoots() const {
#ifdef __ANDROID__
        if (install_roots_) return *install_roots_;
#endif
        return RootsOf(paths_);
    }

    void RefreshInstalledVersions() {
        paths_ = ActiveBuildPaths(RootsOf(paths_));
        Recheck();
        installed_builds_ = InstalledBuilds(RootsOf(paths_));
        if (trophy_page_) {
            trophy_page_->Invalidate();
        }
        prompts_installed_ = InstalledPrompts();
        xbox_available_ = build_ && XboxPromptsAvailable(paths_.app0, *build_, XboxPromptsPatch());
        voice_languages_ = VoiceLanguagesOffered(paths_.app0, build_);
        safe_mode_installed_ = InstalledSafeMode(paths_.app0);
        ApplySavedPatches();
#ifdef __ANDROID__
        if (storage_) storage_->Refresh(!installed_builds_.empty());
#endif
    }

    // Runs every frame so a finished install is picked up whichever page is open.
    void PollInstall() {
        std::string task_error;
        const trg::Task::State state = install_.Finish(&task_error);
        if (state == trg::Task::State::kIdle) {
            return;
        }
#ifdef __ANDROID__
        SetAndroidBusy(false);
        RemoveFolderCopy();
        if (!removing_build_) EndInstallTarget(outcome_ && outcome_->ok());
#endif
        if (removing_build_) {
            FinishRemoval(state, task_error);
            return;
        }
        const std::shared_ptr<InstallResult> outcome = std::move(outcome_);
        if (!outcome) {
            return;
        }
        const InstallMessage message = DescribeInstall(outcome->status);
        if (install_kind_ == PackageKind::kUpdate && !install_source_.empty()) {
            Log("update installation result: %s (%s)", message.title.c_str(), outcome->detail.c_str());
        }
        if (outcome->ok()) {
            if (outcome->status == InstallStatus::kUpToDate) {
                Log("game already up to date: %s", outcome->detail.c_str());
            } else if (outcome->status == InstallStatus::kActivated) {
                Log("game activated: %s", outcome->build->label);
            } else {
                Log("game installed: %zu files (%zu linked), %llu bytes", outcome->files, outcome->linked,
                    static_cast<unsigned long long>(outcome->bytes));
                for (const std::string& line : outcome->language_report) {
                    Log("language resources, %s", line.c_str());
                }
            }
            for (const std::string& line : outcome->site_report) {
                std::printf("%s\n", line.c_str());
            }
            RefreshInstalledVersions();
            if (install_kind_ == PackageKind::kUpdate && !install_source_.empty() && outcome->installed_complete_package &&
                outcome->status == InstallStatus::kActivated && BaseInstalledFor(outcome->build)) {
                replace_source_ = install_source_;
                replace_descriptor_ = install_descriptor_;
                Log("installed complete package of %s kept; it can be replaced by the update laid over the base",
                    outcome->build->label);
            }
            launcher_->SetStatus(std::string(message.title) + ". " + message.text, 6.0);
            return;
        }
        if (outcome->status == InstallStatus::kCancelled) {
            Log("game install cancelled");
            launcher_->SetStatus(std::string(message.title) + ". " + message.text, 6.0);
            return;
        }
        if (install_kind_ == PackageKind::kUpdate && !install_source_.empty() && outcome->installed_complete_package &&
            (outcome->status == InstallStatus::kAlreadyContainsUpdate ||
             outcome->status == InstallStatus::kCompletePackageNeedsReplace) &&
            BaseInstalledFor(outcome->build)) {
            replace_source_ = install_source_;
            replace_descriptor_ = install_descriptor_;
            Log("installed complete package of %s kept; it can be replaced by the update laid over the base",
                outcome->build->label);
        }
        if (outcome->status == InstallStatus::kAlreadyContainsUpdate && outcome->build) {
            launcher_->SetStatus(Tr("The active game is a complete package that already includes version ") +
                                     std::string(outcome->build->version) + Tr("."),
                                 6.0);
            return;
        }
        for (const std::string& line : outcome->diagnostics) {
            std::printf("%s\n", line.c_str());
        }
        installed_builds_ = InstalledBuilds(RootsOf(paths_));
        Log("game install failed: %s (%s)", message.title.c_str(), outcome->detail.c_str());
        install_failure_ = message.title;
        install_failure_text_ = message.text;
        if (outcome->recognized) {
            install_failure_text_ = std::string(outcome->recognized->label) + " " +
                                    Tr("was recognized, but this executable variant is not supported yet.") + " " + message.text;
        }
        launcher_->SetStatus(Tr("Install failed: ") + install_failure_, 8.0);
    }

    static const char* ProvenanceText(InstallProvenance provenance) {
        switch (provenance) {
        case InstallProvenance::kBasePackage: return "Base game.";
        case InstallProvenance::kUpdateLayers: return "Update laid over the base game. It can be removed.";
        case InstallProvenance::kCompletePackage:
            return "Complete package: the base game and the update in one. There is no separate update to remove.";
        case InstallProvenance::kNone: break;
        }
        return "";
    }

    bool HasDependentUpdates(const GameBuild& build) const {
        return build.layers.size() == 1 &&
               std::any_of(installed_builds_.begin(), installed_builds_.end(), [&](const InstalledBuild& entry) {
                   return entry.provenance == InstallProvenance::kUpdateLayers &&
                          std::string_view(entry.build->title_id) == build.title_id;
               });
    }

    void InstalledVersionRows(trg::Ui& ui) {
        if (installed_builds_.empty()) {
            return;
        }
        ui.Spacer(4);
        ui.Heading("Installed versions");
        const InstalledBuild* active = nullptr;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        for (const InstalledBuild& entry : installed_builds_) {
            std::string help = Tr(ProvenanceText(entry.provenance));
            if (!entry.has_image) {
                help += std::string(" ") + Tr("Not ready: install it again.");
            }
            const bool required_by_update = HasDependentUpdates(*entry.build);
            if (required_by_update) {
                help += std::string(" ") + Tr("Required by an installed update.");
            }
            const std::string name = BuildDisplayName(*entry.build);
            ui.Row(name.c_str(), help.c_str());
            ImGui::PushID(entry.build->folder);
            const float half = std::max(80.0f, (ImGui::GetContentRegionAvail().x - spacing) * 0.5f);
            if (entry.active) {
                active = &entry;
                ImGui::BeginDisabled(true);
                ImGui::Button(Tr("Active version"), ImVec2(half, 0));
                ImGui::EndDisabled();
            } else {
                ImGui::BeginDisabled(install_.running() || !entry.has_image || BuildPinned());
                if (ImGui::Button(Tr("Switch to this version"), ImVec2(half, 0))) {
                    SwitchToBuild(*entry.build);
                }
                ImGui::EndDisabled();
            }
            ImGui::SameLine();
            const bool busy = install_.running() || prompts_.running();
            ImGui::BeginDisabled(busy);
            if (RemoveVersionButton()) {
                Log("remove version requested: %s", entry.build->label);
                remove_dialog_.Request(RootsOf(paths_), *entry.build, entry.active, RemovalBlockedReason());
                if (remove_dialog_.blocked()) {
                    std::string reason = remove_dialog_.message();
                    std::replace(reason.begin(), reason.end(), '\n', ' ');
                    Log("removal blocked: %s", reason.c_str());
                }
            }
            if (busy && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", Tr("Wait for the current game files operation to finish."));
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        if (active && active->provenance == InstallProvenance::kCompletePackage && !BaseInstalledFor(active->build) &&
            BaseBuildOf(*active->build)) {
            ui.Row("Base game");
            ImGui::TextWrapped("%s", Tr("To play the base game again, install its base package with Reinstall game. "
                                        "The complete package stays installed."));
        }
        ui.EndRows();
        if (const GameBuild* target = remove_dialog_.target()) {
            const RemoveVersionChoice choice = remove_dialog_.Draw(ui.scale());
            if (choice == RemoveVersionChoice::kConfirmed) {
                Log("removal confirmed: %s", target->label);
                RemoveVersion(*target);
            } else if (choice == RemoveVersionChoice::kCancelled) {
                Log("removal cancelled: %s", target->label);
            }
        }
    }

    void SwitchToBuild(const GameBuild& build) {
        if (install_.running() || BuildPinned()) {
            return;
        }
        if (OtherProcessRunning(trg::update::CurrentExecutablePath())) {
            launcher_->SetStatus(Tr("Close the game before switching the game version"), 6.0);
            return;
        }
        install_failure_.clear();
        install_failure_text_.clear();
        replace_source_.clear();
        replace_descriptor_.reset();
        install_source_.clear();
        install_descriptor_.reset();
        install_kind_ = PackageKind::kBase;
        outcome_ = std::make_shared<InstallResult>();
        const bool started = install_.Start(
            "Checking the installed version...", [outcome = outcome_, roots = RootsOf(paths_), target = &build](trg::Task&) {
                *outcome = ActivateInstalledBuild(roots, *target);
                return outcome->ok() ? std::string() : std::string(DescribeInstall(outcome->status).title);
            });
        if (started) {
            Log("switching the active game to %s", build.label);
        }
    }

    // Whether the base an update is laid over is installed, so replacing a complete package can succeed.
    bool BaseInstalledFor(const GameBuild* build) const {
        const GameBuild* base = build ? BaseBuildOf(*build) : nullptr;
        return base && std::any_of(installed_builds_.begin(), installed_builds_.end(),
                                   [&](const InstalledBuild& entry) { return entry.build == base && entry.has_image; });
    }

    const char* RemovalBlockedReason() const {
        if (install_.running() || prompts_.running()) {
            return "Wait for the current game files operation to finish.";
        }
        if (BuildPinned()) {
            return "Unset DCP_GAME_BUILD before removing a version.";
        }
        if (OtherProcessRunning(trg::update::CurrentExecutablePath())) {
            return "Close the game before removing a version";
        }
        return nullptr;
    }

    void RemoveVersion(const GameBuild& target) {
        if (const char* reason = RemovalBlockedReason()) {
            Log("removal blocked for %s: %s", target.label, reason);
            launcher_->SetStatus(Tr(reason), 8.0);
            return;
        }
        install_failure_.clear();
        install_failure_text_.clear();
        replace_source_.clear();
        replace_descriptor_.reset();
        auto result = std::make_shared<RemoveBuildResult>();
        const bool started = install_.Start(
            "Removing installed version...",
            [result, roots = RootsOf(paths_), target = &target](trg::Task&) {
                *result = RemoveInstalledBuild(roots, *target);
                return result->ok() ? std::string() : result->detail;
            });
        if (started) {
            removal_result_ = std::move(result);
            removing_build_ = &target;
            Log("removal started: %s", target.label);
        } else {
            Log("removal blocked for %s: another operation is running", target.label);
            launcher_->SetStatus(Tr("Wait for the current game files operation to finish."), 8.0);
        }
    }

    void FinishRemoval(trg::Task::State state, const std::string& task_error) {
        const GameBuild* target = std::exchange(removing_build_, nullptr);
        const auto result = std::move(removal_result_);
        if (state == trg::Task::State::kFailed || !result->ok()) {
            const std::string& detail = task_error.empty() ? result->detail : task_error;
            Log("removal failed for %s: %s", target->label, detail.c_str());
            install_failure_ = Tr("Could not remove the installed version");
            install_failure_text_ = detail;
            if (result->status == RemoveStatus::kInUse) {
                install_failure_text_ += std::string(" ") + Tr("Close programs using the game files and try again.");
            }
            installed_builds_ = InstalledBuilds(RootsOf(paths_));
            launcher_->SetStatus(install_failure_, 8.0);
            return;
        }
        Log("removal completed: %s%s%s", target->label, result->detail.empty() ? "" : " (cleanup pending) ",
            result->detail.c_str());
        if (result->fallback_build) {
            Log("fallback version activated: %s", result->fallback_build->label);
        }
        RefreshInstalledVersions();
        launcher_->SetStatus(std::string(Tr("Version removed: ")) + BuildDisplayName(*target), 8.0);
    }

    void PageDisplay(trg::Ui& ui) {
        const DcpAspectRatio& previous_aspect = SavedAspectRatio();
#ifdef __ANDROID__ // the driver decides whether the game renders at all, so it comes first
        GpuDriverRows(ui);
        ui.Heading("Screen");
#endif
#ifndef __ANDROID__ // Android: the game fills the screen; no window or monitor to choose
        ui.Choice("Display mode", "Borderless Fullscreen fills the monitor. F11 switches while playing.", kDisplayModeKey,
                  "windowed", {{"windowed", "Windowed"}, {"borderless", "Borderless Fullscreen"}}, 2);
        ui.Row("Window size", kWindowSizeHelp);
        WindowSizeCombo();
        ui.Row("Monitor", kMonitorHelp);
        MonitorCombo();
#endif
        std::vector<trg::Option> aspects;
        const bool restricted = RestrictedToNativeResolution(build_);
        if (!restricted) {
            aspects.push_back({DCP_ASPECT_AUTO_KEY, kAutomaticAspectName});
        }
        for (const DcpAspectRatio& aspect : dcp_aspect_ratios) {
            if (!restricted || std::string_view(aspect.key) == kDefaultAspectRatio) {
                aspects.push_back({aspect.key, aspect.name});
            }
        }
        ui.Combo("Aspect Ratio", restricted ? kRestrictedAspectRatioHelp : kAspectRatioHelp, kAspectRatioKey,
                 kDefaultAspectRatio, aspects);
        if (&SavedAspectRatio() != &previous_aspect) {
            const int height = settings_.GetInt(kWindowHeightKey, kDefaultWindowHeight);
            settings_.SetInt(kWindowWidthKey, WindowSizeOf(height, SavedAspectRatio()).width);
        }
        const bool ultrawide_available = TrueUltrawideAvailable(build_);
        if (dcp_true_aspect_applies(&SavedAspectRatio())) {
            ImGui::BeginDisabled(!ultrawide_available);
            ui.Toggle("True Aspect Ratio", ultrawide_available ? kTrueAspectRatioHelp : kUnverifiedTrueAspectRatioHelp,
                      kTrueAspectRatioKey, AspectRatioIsAutomatic(settings_), "Off", "On");
            ImGui::EndDisabled();
        } else if (dcp_true_ultrawide_applies(&SavedAspectRatio())) {
            ImGui::BeginDisabled(!ultrawide_available);
            ui.Toggle("True Ultrawide", ultrawide_available ? kTrueUltrawideHelp : kUnverifiedTrueUltrawideHelp,
                      kTrueUltrawideKey, false, "Off", "On");
            ImGui::EndDisabled();
        }
        CameraRows(ui);
#ifndef __ANDROID__ // Android: Vulkan only; the GPU Driver section chooses the driver
        RendererRow(ui);
        ui.Row("Graphics card", kGraphicsCardHelp);
        GraphicsCardCombo();
#endif
        ui.Toggle("VSync", kVSyncHelp, kVSyncKey, true, "Off", "On");
#ifdef __ANDROID__
        AndroidRenderingRows(ui);
#endif
        std::vector<trg::Option> presentations;
        for (const PresentationChoice& choice : kPresentationChoices) {
            presentations.push_back({std::string(choice.key), std::string(choice.name)});
        }
        ui.Choice("Presentation", kPresentationHelp, kPresentationKey, kDefaultPresentation, presentations, 2);
        ui.Heading("Scaling and sharpening");
        ui.Toggle("Upscaling", kUpscaleHelp, kUpscaleKey, false, "Off", "FSR 1");
        ui.Toggle("Sharpening", kSharpenHelp, kSharpenKey, true, "Off", "On");
        ImGui::BeginDisabled(!settings_.GetBool(kSharpenKey, true));
        ui.SliderInt("Sharpening strength", "How strong the sharpening is.", kSharpenStrengthKey, 75, 0, 100, "%d%%", 5);
        ImGui::EndDisabled();
        ui.EndRows();
    }

    static void CameraRows(trg::Ui& ui) {
        std::vector<trg::Option> modes, zooms;
        for (int mode = 0; mode < ADVANCED_CAMERA_MODE_COUNT; ++mode) {
            modes.push_back({advanced_camera_mode_key(mode),
                             mode == ADVANCED_CAMERA_ORIGINAL ? "Original (Default)" : advanced_camera_mode_label(mode)});
        }
        for (int zoom = 0; zoom < ADVANCED_CAMERA_ZOOM_COUNT; ++zoom) {
            zooms.push_back({advanced_camera_zoom_key(zoom),
                             zoom == ADVANCED_CAMERA_ZOOM_DYNAMIC ? "Dynamic (Default)" : advanced_camera_zoom_label(zoom)});
        }
        ui.Choice("Camera Mode", kCameraModeHelp, kCameraModeKey, "original", modes, 3);
        ui.Combo("Camera Zoom", kCameraZoomHelp, kCameraZoomKey, "dynamic", zooms);
    }

    // The selected monitor, or on Android the screen the game fills; 0 x 0 when none is known.
    SDL_Point DisplayShape() const {
#ifdef __ANDROID__
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        return {int(screen.x), int(screen.y)};
#else
        const Display* display = DisplayForSetting(displays_, settings_.GetInt(kMonitorKey, 1));
        return display ? SDL_Point{display->bounds.w, display->bounds.h} : SDL_Point{0, 0};
#endif
    }

    const DcpAspectRatio& SavedAspectRatio() const {
        const SDL_Point display = DisplayShape();
        return dcp_aspect_ratios[dcp_aspect_resolve(settings_.Get(kAspectRatioKey, kDefaultAspectRatio).c_str(),
                                                    display.x, display.y)];
    }

    void WindowSizeCombo() {
        int width = settings_.GetInt(kWindowWidthKey, kDefaultWindowWidth);
        int height = settings_.GetInt(kWindowHeightKey, kDefaultWindowHeight);
        if (width <= 0 || height <= 0) {
            width = kDefaultWindowWidth;
            height = kDefaultWindowHeight;
        }
        const WindowSize current{width, height};
        if (ImGui::BeginCombo("##window_size", WindowSizeLabel(current).c_str())) {
            for (const WindowSize size : WindowSizesFor(SavedAspectRatio())) {
                const bool selected = size == current;
                if (trg::Selectable(WindowSizeLabel(size).c_str(), selected) && !selected) {
                    settings_.SetInt(kWindowWidthKey, size.width);
                    settings_.SetInt(kWindowHeightKey, size.height);
                }
            }
            ImGui::EndCombo();
        }
    }

    void GraphicsCardCombo() {
        if (gpu_names_.empty()) {
            ImGui::TextUnformatted(Tr(GraphicsCardsProblem(cards_)));
            return;
        }
        const std::string current = settings_.Get(kGraphicsCardKey);
        if (ImGui::BeginCombo("##graphics_card", current.c_str())) {
            for (const std::string& name : gpu_names_) {
                if (trg::Selectable(name.c_str(), name == current) && name != current) {
                    settings_.Set(kGraphicsCardKey, name);
                }
            }
            ImGui::EndCombo();
        }
    }

    void RendererRow(trg::Ui& ui) {
        const std::string saved = settings_.Get(kRendererKey, kDefaultRenderer);
        const std::string saved_card = settings_.Get(kGraphicsCardKey);
        const CardProfiles* card = cards_.Selected(saved_card);
        const auto label = [&](const RendererChoice& choice) {
            std::string text = Tr(std::string(choice.name).c_str());
            if (RendererUnsupported(card, DcpRenderer::ParseChoice(choice.key))) {
                text += std::string(" ") + Tr("(not supported)");
            }
            return text;
        };
        const RendererChoice* current = &kRendererChoices[0];
        for (const RendererChoice& choice : kRendererChoices) {
            if (choice.key == saved) {
                current = &choice;
            }
        }
        ui.RowLeft("Renderer", kRendererHelp);
        const RendererNote note = RendererRowNote(cards_, saved_card, DcpRenderer::ParseChoice(current->key));
        if (*note.format) {
            char line[384];
            std::snprintf(line, sizeof(line), Tr(note.format), note.profile.c_str(), note.missing.c_str());
            ui.Help(line);
        }
        ui.RowControl();
        if (ImGui::BeginCombo("##renderer", label(*current).c_str())) {
            for (const RendererChoice& choice : kRendererChoices) {
                const bool selected = &choice == current;
                if (trg::Selectable(label(choice).c_str(), selected) && !selected) {
                    settings_.Set(kRendererKey, std::string(choice.key));
                }
            }
            ImGui::EndCombo();
        }
    }

    void MonitorCombo() {
        const int current = settings_.GetInt(kMonitorKey, 1);
        if (ImGui::BeginCombo("##monitor", MonitorLabel(current, displays_).c_str())) {
            for (int i = 1; i <= static_cast<int>(displays_.size()); ++i) {
                if (trg::Selectable(MonitorLabel(i, displays_).c_str(), i == current) && i != current) {
                    settings_.SetInt(kMonitorKey, i);
                }
            }
            ImGui::EndCombo();
        }
    }

    void PageGraphics(trg::Ui& ui) {
        const bool custom = !RestrictedToNativeResolution(build_);
        std::vector<trg::Option> options;
        for (const DcpResolution& resolution : dcp_resolutions) {
            if (custom || std::string_view(resolution.key) == kNativeResolution) {
                options.push_back({resolution.key, ResolutionLabel(resolution)});
            }
        }
        ui.Combo("Render resolution", custom ? kRenderResolutionHelp : kRestrictedRenderResolutionHelp,
                 kRenderResolutionKey, kNativeResolution, options);
        ui.Toggle("Anti-aliasing", kAntiAliasingHelp, kAntiAliasingKey, false, "Off", "SMAA");
        ui.Combo("Texture filtering", kAnisotropyHelp, kAnisotropyKey, "0",
                 {{"0", "Game"}, {"2", "2x"}, {"4", "4x"}, {"8", "8x"}, {"16", "16x"}});
        ui.EndRows();
    }

    void PageGameplay(trg::Ui& ui) {
        std::vector<trg::Option> languages;
        for (const TextLanguage& language : text_languages_) {
            languages.push_back({std::string(language.key), std::string(language.name)});
        }
        ui.Combo("Menu & Subtitles", kTextLanguageHelp, kTextLanguageKey, text_languages_.front().key.data(), languages);
        if (!voice_languages_.empty()) {
            std::vector<trg::Option> voices{{dcp_voice_language_key(DCP_VOICE_DEFAULT), dcp_voice_language_name(DCP_VOICE_DEFAULT)}};
            for (const int language : voice_languages_) {
                voices.push_back({dcp_voice_language_key(language), dcp_voice_language_name(language)});
            }
            ui.Combo("Voice Language", kVoiceLanguageHelp, kVoiceLanguageKey, VoiceLanguageSetting(settings_).c_str(),
                     voices);
        }
        ui.Toggle("Skip Intro", kSkipIntroHelp, kSkipIntroKey, false, "Off", "On");
        std::vector<trg::Option> frame_rates;
        for (const int fps : {30, 60, 90, 120, 144, 165, 240, 0}) {
            frame_rates.push_back({std::to_string(fps), FrameRateLabel(fps)});
        }
        ui.Combo("Frame rate", kFrameRateHelp, kFrameRateKey, "60", frame_rates);
#ifndef __ANDROID__ // Android: the game has no title bar
        ui.Toggle("Frame rate in title", kShowFpsTitleHelp, kShowFpsTitleKey, false, "Off", "On");
        ui.Toggle("Render resolution in title", kShowResolutionTitleHelp, kShowResolutionTitleKey, false, "Off", "On");
#endif
        ui.Toggle("Frame counter", kFrameCounterHelp, kShowFrameCounterKey, false, "Hidden", "Shown");
        ui.Row("Arachnophobia Safe Mode", kArachnophobiaHelp);
        ArachnophobiaToggle(ui);
        ui.Toggle("Story Skip Offer", kStorySkipOfferHelp, kStorySkipOfferKey, false, "Off", "On");
        ui.Toggle("Tutorial Skip Offer", kTutorialSkipOfferHelp, kTutorialSkipOfferKey, false, "Off", "On");
        if (UnlockGalleryAvailable(build_)) {
            ui.Toggle("Unlock Gallery", kUnlockGalleryHelp, kUnlockGalleryKey, false, "Off", "On");
        }
        if (BossBattleAvailable(build_)) {
            ui.Toggle("Enable Boss Battle", kEnableBossBattleHelp, kEnableBossBattleKey, false, "Off", "On");
            ui.Toggle("Share Boss Battle Statistics", kShareBossBattleStatisticsHelp, kShareBossBattleStatisticsKey, false, "Off",
                      "On");
        } else {
            ui.Info("Enable Boss Battle", kBossBattleUnverifiedText);
        }
#ifdef __ANDROID__
        ui.Toggle("Share Device Diagnostics", kShareDeviceDiagnosticsHelp, kShareDeviceDiagnosticsKey, false, "Off", "On");
#endif
        ui.Toggle("Unlock Labyrinth of Chaos", kUnlockLabyrinthHelp, kUnlockLabyrinthKey, false, "Off", "On");
        ui.Toggle("Unlock Ultimate + Tower of Mirages", kUnlockUltimateTowerHelp, kUnlockUltimateTowerKey, false, "Off", "On");
        if (AiCompanionCookingAvailable(build_)) {
            ui.Toggle("AI Companion Cooking", kAiCompanionCookingHelp, kAiCompanionCookingKey, false, "Off", "On");
        } else {
            ui.Info("AI Companion Cooking", kAiCompanionCookingUnverifiedText);
        }
        if (StopCookingTimerAvailable(build_)) {
            ui.Toggle("Stop Cooking Timer", kStopCookingTimerHelp, kStopCookingTimerKey, false, "Off", "On");
        } else {
            ui.Info("Stop Cooking Timer", kAiCompanionCookingUnverifiedText);
        }
        if (kSeparateGameProcessAvailable) {
            ui.Toggle("Allow overlay programs", kAllowOverlayProgramsHelp, kAllowOverlayProgramsKey, false, "Off", "On");
        }
        ui.EndRows();
    }

    void PageCheats(trg::Ui& ui) {
        if (OnlinePlayOn()) {
            ui.Help(cheats::kOnlineLockoutText);
            ui.EndRows();
            return;
        }
        std::string help = Tr(cheats::kLauncherHelp);
        if (const size_t at = help.find("F10"); at != std::string::npos) {
            help.replace(at, 3, KeyDisplayName(SavedKey(settings_, DCP_KEY_HOTKEY_CHEATS)));
        }
        ui.Help(help.c_str());
        ui.Spacer(6);
        const bool blocked = !CheatsAvailable(build_);
        if (blocked) {
            ui.Help((std::string(Tr("Cheats are not available for ")) + build_->label + ".").c_str());
            ui.Spacer(4);
        }
        ImGui::BeginDisabled(blocked);
        for (const cheats::CheatInfo& cheat : cheats::kCheats) {
            ui.Toggle(cheat.label, cheat.description, cheat.key, cheats::kCheatDefault, "Off", "On");
        }
        std::vector<trg::Option> movement;
        for (const cheats::Choice& choice : cheats::kMovementSpeedChoices) {
            movement.push_back({choice.saved, choice.label});
        }
        ui.Combo(cheats::kMovementSpeedName, cheats::kMovementSpeedHelp, cheats::kMovementSpeedKey, "1", movement);
        std::vector<trg::Option> experience;
        for (const cheats::Choice& choice : cheats::kExperienceChoices) {
            experience.push_back({choice.saved, choice.label});
        }
        ui.Combo(cheats::kExperienceMultiplierName, cheats::kExperienceMultiplierHelp, cheats::kExperienceMultiplierKey,
                 "1", experience);
        std::vector<trg::Option> taken;
        for (const cheats::Choice& choice : cheats::kDamageTakenChoices) {
            taken.push_back({choice.saved, choice.label});
        }
        ui.Combo(cheats::kDamageTakenName, cheats::kDamageTakenHelp, cheats::kDamageTakenKey, "100", taken);
        std::vector<trg::Option> damage_multiplier;
        for (const cheats::Choice& choice : cheats::kDamageMultiplierChoices) {
            damage_multiplier.push_back({choice.saved, choice.label});
        }
        ui.Combo(cheats::kDamageMultiplierName, cheats::kDamageMultiplierHelp, cheats::kDamageMultiplierKey, "1",
                 damage_multiplier);
        ImGui::EndDisabled();
        ui.EndRows();
    }

    void PageControls(trg::Ui& ui) {
        ui.Info("Controller", "Automatic: Xbox controllers work without setup.");
#ifdef __ANDROID__
        if (!on_screen_controller_) on_screen_controller_.emplace(Utf8(dcp::OnScreenControllerFile(UserDir())));
        dcp::ReloadTouchSettingsOnEntry(*on_screen_controller_, ImGui::GetFrameCount(), touch_page_frame_);
        dcp::OnScreenControllerRow(ui, *on_screen_controller_);
        dcp::SettingsButtonRow(ui, *on_screen_controller_);
#endif
        ui.Row("Controller prompts", kControllerPromptsHelp);
        ControllerPromptsCombo(ui);
        if (build_ && !xbox_available_) {
            ui.Help("Xbox prompts are not available for this game build.");
        }
        ui.Toggle("Japanese Menu Buttons", JapaneseMenuButtonsHelp().c_str(), kJapaneseMenuButtonsKey, false, "Off", "On");
        ui.Toggle("Controller Rumble", kControllerRumbleHelp, kControllerRumbleKey, true, "Off", "On");
        ui.Toggle("Nintendo Controls", kNintendoControlsHelp, kNintendoControlsKey, false, "Off", "On");
#ifndef __ANDROID__ // Android: the game reads gamepads and the touch overlay, which has its own settings
        std::vector<trg::Option> keyboard_players;
        for (int setting = 0; setting < DCP_KEYBOARD_PLAYER_COUNT; ++setting) {
            keyboard_players.push_back({dcp_keyboard_player_name(setting), dcp_keyboard_player_label(setting)});
        }
        ui.Choice("Keyboard Player", kKeyboardPlayerHelp, kKeyboardPlayerKey, dcp_keyboard_player_name(DCP_KEYBOARD_PLAYER_AUTO),
                  keyboard_players);
        if (ui.ConfirmRow("Keyboard defaults", "Puts the keyboard controls and the port hotkeys back to their defaults.",
                          "Reset to defaults", "Put every key back to its default?", "Reset")) {
            ResetKeys(settings_);
            ui.SetStatus("Keys reset to defaults.");
        }
        if (ui.Section("Controller Assignment", true)) {
            RefreshControllers();
            DrawControllerAssignments(ui, controllers_);
        }
        if (ui.Section("Keyboard controls", true)) {
            ui.Help("Click a key, then press the new one. Esc cancels. A key can be used for more than one control.");
            for (int action = 0; action < DCP_KEY_FIRST_HOTKEY; ++action) {
                KeyRow(ui, static_cast<DcpKeyAction>(action));
            }
        }
        if (ui.Section("Mouse", true)) {
            MouseControls(ui);
        }
        if (ui.Section("Touchscreen", true)) {
            TouchscreenControls(ui);
        }
        if (ui.Section("Port hotkeys", true)) {
            for (int action = DCP_KEY_FIRST_HOTKEY; action < DCP_KEY_COUNT; ++action) {
                KeyRow(ui, static_cast<DcpKeyAction>(action));
            }
        }
#endif
        if (ui.Section("Controller shortcuts", true)) {
            ui.Info("Options menu", "L3 + R3");
            ui.Toggle("Controller Exit Shortcut", kControllerExitShortcutHelp, kControllerExitShortcutKey, true, "Off", "On");
            std::vector<trg::Option> comms_chords;
            for (const auto& chord : dcp::comms::kControllerShortcuts) {
                comms_chords.push_back({chord.name, chord.label});
            }
            ui.Choice("Controller Comms Wheel Shortcut", kControllerCommsWheelHelp, dcp::comms::kControllerShortcutKey,
                      dcp::comms::kControllerShortcuts[dcp::comms::kDefaultControllerShortcut].name, comms_chords);
            std::vector<trg::Option> chords;
            for (const auto& chord : dcp::highlight::kChords) {
                chords.push_back({chord.name, chord.label});
            }
            ui.Choice("Character Highlight", kCharacterHighlightChordHelp, dcp::highlight::kChordKey,
                      dcp::highlight::kChords[dcp::highlight::kDefaultChord].name, chords);
        }
    }

#ifndef __ANDROID__
    void RefreshControllers() {
        const auto now = std::chrono::steady_clock::now();
        if (controllers_read_ != std::chrono::steady_clock::time_point{} && now - controllers_read_ < std::chrono::milliseconds(500)) {
            return;
        }
        if (controllers_read_ == std::chrono::steady_clock::time_point{}) {
            LoadUserControllerMappings(settings_.file());
        }
        controllers_read_ = now;
        controllers_ = DetectControllers();
    }
#endif

    void TouchscreenControls(trg::Ui& ui) {
        std::vector<trg::Option> modes;
        for (int mode = 0; mode < DCP_TOUCHSCREEN_MODE_COUNT; ++mode) {
            modes.push_back({dcp_touchscreen_mode_name(mode), dcp_touchscreen_mode_label(mode)});
        }
        ui.Choice("Touchscreen Mode", kTouchscreenModeHelp, dcp_touchscreen_mode_key,
                  dcp_touchscreen_mode_name(DCP_TOUCHSCREEN_MODE_PS4_TOUCHPAD), modes);
    }

    void MouseControls(trg::Ui& ui) {
        ui.Toggle("Mouse Controls", kMouseControlsEnabledHelp, dcp_mouse_controls_key, true, "Off", "On");
        ui.Help(kMouseControlsHelp);
        ImGui::BeginDisabled(!SavedMouse(settings_).controls);
        if (ui.ConfirmRow("Mouse defaults", "Puts the mouse buttons, wheel, Pointer Control Mode and pointer sensitivity back to their defaults.",
                          "Reset to defaults", "Put every mouse control back to its default?", "Reset")) {
            ResetMouse(settings_);
            mouse_capture_.clear();
            ui.SetStatus("Mouse controls reset to defaults.");
        }
        const DcpMouseMap mouse = SavedMouse(settings_);
        for (const int button : {DCP_MOUSE_LEFT, DCP_MOUSE_RIGHT, DCP_MOUSE_MIDDLE, DCP_MOUSE_X1, DCP_MOUSE_X2}) {
            MouseButtonRow(ui, mouse, button);
        }
        std::vector<trg::Option> modes;
        for (int mode = 0; mode < DCP_POINTER_MODE_COUNT; ++mode) {
            modes.push_back({dcp_pointer_mode_name(mode), dcp_pointer_mode_label(mode)});
        }
        ui.Choice("Pointer Control Mode", kPointerModeHelp, dcp_pointer_mode_key, dcp_pointer_mode_name(DCP_POINTER_MODE_HOLD),
                  modes);
        if (dcp_trackpad_steam_deck_value(std::getenv("SteamDeck"))) {
            std::vector<trg::Option> trackpad;
            for (int setting = 0; setting < DCP_TRACKPAD_SETTING_COUNT; ++setting) {
                trackpad.push_back({dcp_trackpad_setting_name(setting), dcp_trackpad_setting_label(setting)});
            }
            ui.Choice("Steam Deck Trackpad", kSteamDeckTrackpadHelp, dcp_trackpad_key,
                      dcp_trackpad_setting_name(DCP_TRACKPAD_AUTO), trackpad);
        }
        const bool always_on = mouse.pointer_mode == DCP_POINTER_MODE_ALWAYS_ON;
        for (const DcpMouseAction action : {DCP_MOUSE_POINTER_CONTROL, DCP_MOUSE_POINTER_INTERACT}) {
            const bool control = action == DCP_MOUSE_POINTER_CONTROL;
            const char* help = control ? (always_on ? kPointerControlAlwaysOnHelp : kPointerControlHelp) : kPointerInteractionHelp;
            ImGui::BeginDisabled(control && always_on);
            if (const std::optional<int> button = MouseBindRow(ui, dcp_mouse_actions[action].ini_key,
                                                               dcp_mouse_actions[action].label, help, mouse.button[action],
                                                               control)) {
                if (!SetMouseButton(settings_, action, *button)) {
                    ui.SetStatus("Pointer Control and Pointer Interaction need two different mouse buttons.");
                }
            }
            ImGui::EndDisabled();
        }
        SensitivityRow(ui, mouse.sensitivity);
        std::vector<trg::Option> wheel;
        for (int target = 0; target < DCP_WHEEL_TARGET_COUNT; ++target) {
            wheel.push_back({dcp_wheel_target_name(target), dcp_wheel_target_label(target)});
        }
        ui.Combo("Wheel up", kWheelHelp, dcp_wheel_up_key, dcp_wheel_target_name(DCP_WHEEL_NONE), wheel);
        ui.Combo("Wheel down", kWheelHelp, dcp_wheel_down_key, dcp_wheel_target_name(DCP_WHEEL_NONE), wheel);
        ImGui::EndDisabled();
    }

    // What a mouse button presses: the one control it was given, "A + B" for a hand-edited file that gave it several.
    static std::string MouseTargetsText(unsigned targets) {
        std::string text;
        for (int target = 0; target < DCP_PAD_TARGET_COUNT; ++target) {
            if (targets & (1u << target)) {
                text += (text.empty() ? "" : " + ") + std::string(Tr(dcp_pad_target_label(target)));
            }
        }
        return text.empty() ? std::string(Tr("(none)")) : text;
    }

    // One row per mouse button: the control it presses. Pointer Control's own button shows its role instead.
    void MouseButtonRow(trg::Ui& ui, const DcpMouseMap& mouse, int button) {
        const bool locked = dcp_mouse_button_locked(&mouse, button);
        const bool always_on = mouse.pointer_mode == DCP_POINTER_MODE_ALWAYS_ON;
        const char* help = kMouseButtonHelp;
        if (locked) {
            help = always_on ? kMouseButtonInteractionAlwaysOnHelp : kMouseButtonPointerControlHelp;
        } else if (button == mouse.button[DCP_MOUSE_POINTER_INTERACT]) {
            help = kMouseButtonInteractionHelp;
        }
        ui.Row(dcp_mouse_button_label(button), help);
        const unsigned targets = dcp_mouse_button_targets(&mouse, button);
        const std::string shown =
            locked ? std::string(Tr(dcp_mouse_actions[always_on ? DCP_MOUSE_POINTER_INTERACT : DCP_MOUSE_POINTER_CONTROL].label))
                   : MouseTargetsText(targets);
        std::optional<int> chosen;
        ImGui::PushID(button);
        ImGui::BeginDisabled(locked);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##control", shown.c_str())) {
            if (trg::Selectable(Tr("(none)"), targets == 0)) {
                chosen = -1;
            }
            for (int target = 0; target < DCP_PAD_TARGET_COUNT; ++target) {
                if (trg::Selectable(Tr(dcp_pad_target_label(target)), targets == (1u << target))) {
                    chosen = target;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        if (!chosen) {
            return;
        }
        const MouseTargetResult result = SetMouseTarget(settings_, button, *chosen);
        if (result.applied && result.moved_from != DCP_MOUSE_NONE) {
            ui.SetStatus(std::string(Tr(dcp_pad_target_label(*chosen))) + " " + Tr("moved from") + " " +
                         Tr(dcp_mouse_button_label(result.moved_from)) + ".");
        }
    }

    // The slider runs over steps so that Left and Right move it by one step; its text is the percentage.
    void SensitivityRow(trg::Ui& ui, int percent) {
        ui.Row("Mouse Sensitivity", kPointerSensitivityHelp);
        const float default_width = ImGui::CalcTextSize(Tr("Default")).x + 2 * ImGui::GetStyle().FramePadding.x;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - default_width - ImGui::GetStyle().ItemSpacing.x);
        int step = SensitivityStepOf(percent);
        const std::string shown = std::to_string(percent) + "%%";
        ImGui::PushID(dcp_pointer_sensitivity_key);
        if (ImGui::SliderInt("##sensitivity", &step, 0, kSensitivityStepCount - 1, shown.c_str(),
                             ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput)) {
            SetPointerSensitivity(settings_, SensitivityOfStep(step));
        }
        ImGui::SameLine();
        if (ImGui::Button(Tr("Default"), ImVec2(default_width, 0))) {
            SetPointerSensitivity(settings_, DCP_POINTER_SENSITIVITY_DEFAULT);
        }
        ImGui::PopID();
    }

    // A mouse button binding: click the row, then press the mouse button to use. Esc cancels. Returns the button
    // (DCP_MOUSE_NONE for Clear) once chosen.
    std::optional<int> MouseBindRow(trg::Ui& ui, const char* id, const char* label, const char* help, int button,
                                    bool clearable) {
        ui.Row(label, help);
        const float clear_width = clearable ? ImGui::CalcTextSize(Tr("Clear")).x + 2 * ImGui::GetStyle().FramePadding.x : 0;
        const float width = ImGui::GetContentRegionAvail().x - (clearable ? clear_width + ImGui::GetStyle().ItemSpacing.x : 0);
        std::optional<int> chosen;
        ImGui::PushID(id);
        if (mouse_capture_ == id) {
            DrawMouseCapturePrompt(width);
            if (ImGui::GetFrameCount() > mouse_capture_frame_) {
                if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                    mouse_capture_.clear();
                } else if (const int pressed = MouseButtonPressed()) {
                    chosen = pressed;
                    mouse_capture_.clear();
                }
            }
        } else if (ImGui::Button(Tr(dcp_mouse_button_label(button)), ImVec2(width, 0))) {
            mouse_capture_ = id;
            mouse_capture_frame_ = ImGui::GetFrameCount();
        }
        if (clearable) {
            ImGui::SameLine();
            ImGui::BeginDisabled(button == DCP_MOUSE_NONE);
            if (ImGui::Button(Tr("Clear"), ImVec2(clear_width, 0))) {
                chosen = DCP_MOUSE_NONE;
                mouse_capture_.clear();
            }
            ImGui::EndDisabled();
        }
        ImGui::PopID();
        return chosen;
    }

    // The prompt is drawn, not a button: the click that picks Left Mouse must not also press a control.
    static void DrawMouseCapturePrompt(float width) {
        const char* text = Tr("Press a mouse button...  (Esc cancels)");
        const ImVec2 size(width, ImGui::GetFrameHeight());
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::Dummy(size);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), ImGui::GetColorU32(kAccent),
                            ImGui::GetStyle().FrameRounding);
        const ImVec2 extent = ImGui::CalcTextSize(text);
        draw->AddText(ImVec2(origin.x + (size.x - extent.x) * 0.5f, origin.y + (size.y - extent.y) * 0.5f),
                      ImGui::GetColorU32(ImGuiCol_Text), text);
    }

    // The mouse button pressed this frame as a DcpMouseButton, 0 when none.
    static int MouseButtonPressed() {
        static constexpr int kByImGuiButton[] = {DCP_MOUSE_LEFT, DCP_MOUSE_RIGHT, DCP_MOUSE_MIDDLE, DCP_MOUSE_X1, DCP_MOUSE_X2};
        for (int imgui_button = 0; imgui_button < 5; ++imgui_button) {
            if (ImGui::IsMouseClicked(imgui_button, false)) {
                return kByImGuiButton[imgui_button];
            }
        }
        return DCP_MOUSE_NONE;
    }

    std::string JapaneseMenuButtonsHelp() const {
        const bool xbox = prompts_installed_ == PromptStyle::kXbox;
        const char* confirm = Tr(xbox ? "A" : "Cross");
        const char* cancel = Tr(xbox ? "B" : "Circle");
        char text[320];
        std::snprintf(text, sizeof(text), Tr(kJapaneseMenuButtonsHelp), confirm, cancel, cancel, confirm);
        return text;
    }

    void KeyRow(trg::Ui& ui, DcpKeyAction action) {
        const std::optional<ImGuiKey> key = ui.KeyBindRow(Tr(dcp_key_actions[action].label), nullptr,
                                                          KeyDisplayName(SavedKey(settings_, action)));
        if (!key) {
            return;
        }
        if (const int scancode = ScancodeOf(*key)) {
            SetKey(settings_, action, scancode);
        } else {
            ui.SetStatus("That key cannot be used.");
        }
    }

    // The installed state is the truth here; the setting only remembers the choice for the next install.
    void ControllerPromptsCombo(trg::Ui& ui) {
        if (ui.TaskProgress(prompts_)) {
            return;
        }
        const bool ready = files_ == GameFileState::kValid && !install_.running();
        const bool xbox_allowed = !build_ || xbox_available_;
        ImGui::BeginDisabled(!ready || !xbox_allowed);
        const char* shown = ready ? PromptStyleLabel(prompts_installed_) : Tr("Install the game first");
        if (ImGui::BeginCombo("##controller_prompts", Tr(shown))) {
            for (const PromptStyle style : {PromptStyle::kPlayStation, PromptStyle::kXbox}) {
                const bool selected = style == prompts_installed_;
                if (trg::Selectable(Tr(PromptStyleLabel(style)), selected) && !selected) {
                    StartPatches(style, safe_mode_installed_, PatchAction::kPrompts);
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }

    void ApplySavedPatches() {
        if (files_ != GameFileState::kValid || !build_) {
            return;
        }
        const SavedPatchPlan plan = PlanSavedPatches(settings_, paths_.app0, *build_, XboxPromptsPatch());
        if (plan.apply) {
            Log("game patches: applying the saved settings");
            StartPatches(plan.prompts, plan.safe_mode, PatchAction::kRestore);
        }
    }

    // The installed state is the truth here too; the setting only remembers the choice for the next install.
    void ArachnophobiaToggle(trg::Ui& ui) {
        if (ui.TaskProgress(prompts_)) {
            return;
        }
        const bool ready = files_ == GameFileState::kValid && !install_.running();
        ImGui::BeginDisabled(!ready);
        const int chosen = ui.Segmented(kArachnophobiaSafeModeKey, {"Off", "On"}, safe_mode_installed_ ? 1 : 0);
        ImGui::EndDisabled();
        if (chosen >= 0 && (chosen == 1) != safe_mode_installed_) {
            StartPatches(prompts_installed_, chosen == 1, PatchAction::kSafeMode);
        }
    }

    void StartPatches(PromptStyle style, bool safe_mode, PatchAction action) {
        if (prompts_.running() || install_.running() || !build_) {
            return;
        }
        patch_action_ = action;
        prompts_outcome_ = std::make_shared<PromptsResult>();
        const char* title = action == PatchAction::kSafeMode
                                ? (safe_mode ? "Enabling Arachnophobia Safe Mode..." : "Disabling Arachnophobia Safe Mode...")
                            : style == PromptStyle::kXbox ? "Switching to Xbox prompts..."
                                                          : "Restoring PlayStation prompts...";
        const bool started = prompts_.Start(
            title,
            [outcome = prompts_outcome_, style, safe_mode, app0 = paths_.app0, build = *build_](trg::Task& task) {
                PatchHooks hooks;
                hooks.phase = [&task](const char* text) {
                    task.SetLabel(text);
                    task.Progress(0, 0);
                };
                hooks.progress = [&task](uint64_t done, uint64_t total) {
                    task.Progress(static_cast<long long>(done), static_cast<long long>(total));
                    return !task.cancelled();
                };
                *outcome = SetGamePatches(app0, build, style, safe_mode, XboxPromptsPatch(), SpiderSafeModePatch(), hooks);
                if (outcome->ok) {
                    return std::string();
                }
                return std::string(outcome->cancelled ? "Cancelled" : "Could not change the game files");
            });
        if (started) {
            Log("game patches: prompts %s, arachnophobia safe mode %s", PromptStyleKey(style), safe_mode ? "on" : "off");
        }
    }

    // Runs every frame so a finished change is picked up whichever page is open.
    void PollPrompts() {
        if (prompts_.Finish() == trg::Task::State::kIdle) {
            return;
        }
        const std::shared_ptr<PromptsResult> outcome = std::move(prompts_outcome_);
        if (!outcome) {
            return;
        }
        prompts_installed_ = InstalledPrompts();
        xbox_available_ = build_ && XboxPromptsAvailable(paths_.app0, *build_, XboxPromptsPatch());
        voice_languages_ = VoiceLanguagesOffered(paths_.app0, build_);
        safe_mode_installed_ = InstalledSafeMode(paths_.app0);
        if (outcome->ok) {
            Log("game patches: prompts %s, arachnophobia safe mode %s (%s)", PromptStyleKey(prompts_installed_),
                safe_mode_installed_ ? "on" : "off", outcome->detail.c_str());
            Values saved;
            if (patch_action_ != PatchAction::kSafeMode) {
                saved[kControllerPromptsKey] = PromptStyleKey(prompts_installed_);
            }
            if (patch_action_ != PatchAction::kPrompts) {
                saved[kArachnophobiaSafeModeKey] = safe_mode_installed_ ? "1" : "0";
            }
            if (!settings_.SaveNow(saved)) {
                Log("could not save the game patch settings");
            }
            launcher_->SetStatus(
                patch_action_ == PatchAction::kSafeMode
                    ? std::string(Tr("Arachnophobia Safe Mode: ")) +
                          Tr(safe_mode_installed_ ? "On." : "Off.")
                    : std::string(Tr("Controller prompts: ")) + Tr(PromptStyleLabel(prompts_installed_)) + ".",
                6.0);
            return;
        }
        if (outcome->cancelled) {
            Log("game patches: cancelled");
            launcher_->SetStatus("Game files unchanged.", 6.0);
            return;
        }
        Log("game patches: failed: %s", outcome->detail.c_str());
        launcher_->SetStatus("Could not change the game files. See the log.", 8.0);
    }

    std::filesystem::path UserDir() const { return PathFromUtf8(config_.user_dir ? config_.user_dir : "user"); }

    void PollOnline() {
        online_page_->Tick(settings_, ImGui::GetTime());
    }

    bool OnlinePlayOn() const { return ResolveOnlinePlay(settings_.GetBool(kOnlineEnabledKey, false)).on; }

    void KeepCheatsOffOnline() {
        if (OnlinePlayOn() && TurnCheatsOff(settings_)) {
            Log("cheats turned off for Online Play");
        }
    }

    void PageOnline(trg::Ui& ui) { online_page_->Draw(ui); }

    // What the Leaderboards read from this PC, for a worker thread: copies of the paths, no launcher state.
    std::function<LocalSnapshot()> LocalSnapshotLoader() {
        return [user = UserDir(), app0 = files_ == GameFileState::kValid ? paths_.app0 : std::filesystem::path()] {
            LocalSnapshot snapshot;
            snapshot.records = leaderboards::ReadLocalRecords(user);
            auto combat_records = combat::ReadLocalRecords(user);
            if (!combat_records.empty()) {
                const auto saved = character_sync::ReadSnapshot(user);
                const auto& characters = saved.characters;
                for (const auto& record : combat::MergeCopies(std::move(combat_records), saved.copies)) {
                    const auto character = std::ranges::find(characters, record.id, &character_sync::Character::id);
                    const bool known = character != characters.end();
                    snapshot.combat.push_back({record.id, known ? character->name : std::string{},
                                               character_sync::ClassWire(record.klass), record.totals,
                                               known && character->integrity >= 0 ? std::optional<int>(character->integrity)
                                                                                  : std::nullopt,
                                               known ? IntegrityUnknownHelp(character->unknown) : nullptr});
                }
            }
            if (app0.empty()) return snapshot;
            const TrophyPageContent content = LoadTrophyPage(app0, user);
            if (content.np_comm_id.empty()) return snapshot;
            LocalTrophies trophies;
            trophies.np_comm_id = content.np_comm_id;
            const trophies::TrophyView& view = content.view;
            trophies.unlocked = view.unlocked;
            trophies.total = view.total;
            trophies.percent = view.percent;
            const trophies::Grade grades[] = {trophies::Grade::kPlatinum, trophies::Grade::kGold, trophies::Grade::kSilver,
                                              trophies::Grade::kBronze};
            for (int i = 0; i < 4; ++i) {
                trophies.earned[i] = view.unlocked_by_grade[static_cast<size_t>(grades[i])];
                trophies.totals[i] = view.total_by_grade[static_cast<size_t>(grades[i])];
            }
            for (const trophies::TrophyRow& row : view.rows) {
                trophies.trophies.push_back({row.id, static_cast<int>(row.grade), row.masked, row.unlocked, row.name,
                                             trophies::TrophyIconPath(user, content.np_comm_id, row.id)});
            }
            snapshot.trophies = std::move(trophies);
            return snapshot;
        };
    }

    void PageTrophies(trg::Ui& ui) {
        trophy_page_->SetGame(files_ == GameFileState::kValid ? paths_.app0 : std::filesystem::path());
        trophy_page_->Draw(ui);
    }

    void PageSave(trg::Ui& ui) {
        if (save_page_) {
            save_page_->Draw(ui);
        }
    }

    void PageEditor(trg::Ui& ui) {
        if (editor_page_) {
            editor_page_->Draw(ui);
        }
    }

    IncidentPage::Places IncidentPlaces() const {
        const std::filesystem::path logs = PathFromUtf8(config_.logs_dir ? config_.logs_dir : "logs");
        const std::filesystem::path running = config_.log_file ? PathFromUtf8(config_.log_file) : std::filesystem::path();
        return {logs, running, UserDir(), {InstallDir(), UserDir().parent_path(), logs.parent_path()}};
    }

    ReportFacts CurrentReportFacts() const {
        static const std::string operating_system = OperatingSystemText();
        const bool known = build_ && files_ == GameFileState::kValid;
        return {DCP_PORT_VERSION, known ? build_->label : "Not installed", known ? build_->version : "",
                known ? build_->title_id : "", operating_system};
    }

    void PageBugReport(trg::Ui& ui) { incident_page_->Draw(ui, CurrentReportFacts()); }

    void PageAbout(trg::Ui& ui) {
#ifdef __ANDROID__
        ui.Centered("Dragon's Crown Pro", trg::layout::kTextSection, ui.theme().accent, ui.fonts().bold);
        ui.Centered((std::string(Tr("Android Port")) + " \xC2\xB7 v" DCP_PORT_VERSION).c_str(), trg::layout::kTextHelp,
                    ui.theme().dim);
        ui.Spacer(10);
        ui.SponsorCard("Support the project", "This free, open-source project is developed in my spare time.");
        ui.Spacer(10);
#else
        ui.SponsorCard(
            "This open source PC port is maintained and developed in my free time. If you enjoy the project and would "
            "like to support its continued development, you can sponsor my work on GitHub.",
            "Support is completely optional and helps support ongoing improvements and future projects.");
        ui.Paragraph("Dragon's Crown Pro for PlayStation 4, running natively on this PC. The game itself is not included; "
                     "it runs from the user's own copy.");
        ui.Spacer(4);
#endif
        std::error_code ec;
        const std::filesystem::path user = PathFromUtf8(config_.user_dir ? config_.user_dir : "user");
        std::filesystem::create_directories(user, ec);
// Android's private storage opens in no file manager: its paths are listed under Game files below.
#ifndef __ANDROID__
        if (std::filesystem::is_directory(paths_.app0, ec)) {
            ui.FolderRow("Game files", "Where the prepared game is read from.", "Open game folder", Utf8(paths_.app0));
        }
        ui.FolderRow("Saves and settings", "Settings, saves and caches.", "Open user folder", Utf8(user));
        if (ui.ButtonRow("Settings file", "Launcher choices stored as plain text.", "Show settings file") &&
            launcher_->Save()) {
            trg::OpenInFileManager(Utf8(std::filesystem::exists(settings_.file(), ec) ? settings_.file() : user));
        }
#endif
        if (ui.ConfirmRow("Reset settings", "Put the launcher and display settings back to their defaults.",
                          "Reset all settings", "Put every setting back to its default?", "Reset")) {
            settings_.ResetToDefaults();
            launcher_->SetStatus("Settings reset to defaults. Save or press Play to keep them.", 6.0);
            Log("settings reset to defaults (pending)");
        }
        ui.Heading("Diagnostics");
        ui.Toggle("Detailed logging", "Keeps logs for normal sessions. Crash diagnostics are always preserved.",
                  kDetailedLoggingKey, true);
#ifdef __ANDROID__
        if (ui.ButtonRow("Recovery tools",
                         "Import or check the game and export the diagnostic log outside this launcher, for when it "
                         "cannot install or start the game.",
                         "Open recovery tools")) {
            RequestAndroidAction(AndroidAction::kRecovery);
        }
#else
        if (ui.ButtonRow("Logs folder", "Open the folder containing session and crash logs", "Open logs folder")) {
            OpenLogsFolder();
        }
#endif
#ifdef _WIN32
        const char* platform = "Windows x64";
#elif defined(__ANDROID__) && defined(__aarch64__)
        const char* platform = "Android ARM64 (experimental)";
#elif defined(__ANDROID__)
        const char* platform = "Android x86-64 (experimental)";
#else
        const char* platform = "Linux x86-64 (experimental)";
#endif
#ifdef __ANDROID__
        if (ui.Section("Device information")) {
            AndroidDeviceRows(ui);
        }
        if (ui.Section("Game files")) {
            ui.InfoGrid(
                {{"Game files", std::filesystem::is_directory(paths_.app0, ec) ? Utf8(paths_.app0) : Tr("Not installed")},
                 {"Saves and settings", Utf8(user)}});
        }
        if (ui.Section("Project information")) {
            ui.Paragraph("Dragon's Crown Pro for PlayStation 4, running natively on this PC. The game itself is not "
                         "included; it runs from the user's own copy.");
            PortFacts(ui, platform);
        }
#else
        PortFacts(ui, platform);
#endif
    }

    void PortFacts(trg::Ui& ui, const char* platform) {
        ui.InfoGrid({{"Port version", DCP_PORT_VERSION},
                     {"Game", InstalledGameName(files_, build_)},
                     {"Renderer", "Vulkan"},
                     {"Platform", platform}});
        char libraries[96];
        std::snprintf(libraries, sizeof(libraries), "SDL %d.%d.%d  \xC2\xB7  Dear ImGui %s  \xC2\xB7  TRG Launcher %s",
                      SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
                      SDL_VERSIONNUM_MICRO(SDL_GetVersion()), IMGUI_VERSION, DCP_TRG_LAUNCHER_VERSION);
        ui.Info("Libraries", libraries);
        ui.Link(kPortRepository, kPortUrl);
    }

    void OpenLogsFolder() {
        if (!config_.logs_dir || !*config_.logs_dir) {
            Log("could not open the logs folder: no logs directory is configured");
            launcher_->SetStatus("Could not open the logs folder.", 6.0);
            return;
        }
        std::error_code ec;
        std::filesystem::path folder = PathFromUtf8(config_.logs_dir);
        std::filesystem::create_directories(folder, ec);
        if (!std::filesystem::is_directory(folder, ec)) {
            Log("could not create the logs folder %s: %s", Utf8(folder).c_str(), ec.message().c_str());
            const std::filesystem::path parent = folder.parent_path();
            ec.clear();
            if (parent.empty() || !std::filesystem::is_directory(parent, ec)) {
                launcher_->SetStatus("Could not open the logs folder.", 6.0);
                return;
            }
            folder = parent;
        }
        trg::OpenInFileManager(Utf8(folder));
    }

    const DcpLauncherConfig& config_;
    LauncherSettings& settings_;
    GamePaths paths_;
    GameFileState files_;
    const GameBuild* build_ = nullptr;
    std::vector<TextLanguage> text_languages_;
    LauncherHost host_;
    DcpPng::Image header_art_image_;
    ImTextureID header_art_{};
    int header_art_width_ = 0;
    int header_art_height_ = 0;
    ImTextureID sponsor_icon_{};
    DcpPng::Image home_art_image_;
    ImTextureID home_art_{};
    int home_art_width_ = 0;
    int home_art_height_ = 0;
    std::map<std::pair<PageId, int>, ImTextureID> page_icons_;
    std::map<std::pair<std::string, int>, ImTextureID> file_icons_;
    float header_art_aspect_ = kHeaderArtAspect;
    std::vector<Display> displays_;
    std::vector<std::string> gpu_names_;
    GraphicsCards cards_;
#ifdef __ANDROID__
    AndroidDriverPage driver_{[](const std::string& command) {
                                  Log("GPU driver: %s", command.c_str());
                                  SendDriverCommand(command);
                              },
                              [](const std::string& reason) { Log("GPU driver: %s", reason.c_str()); }};
#endif
    trg::Fonts fonts_;
    std::unique_ptr<trg::Launcher> launcher_;
    std::unique_ptr<trg::update::UpdateController> updater_;
    std::unique_ptr<HomePage> home_page_;
    std::unique_ptr<TrophyPage> trophy_page_;
    std::unique_ptr<OnlinePage> online_page_;
    std::unique_ptr<LeaderboardPage> leaderboard_page_;
    SaveSelection save_selection_;
    std::unique_ptr<EditorPage> editor_page_;
    std::unique_ptr<SavePage> save_page_;
    std::optional<SavePick> browser_save_pick_;
    std::unique_ptr<IncidentPage> incident_page_;
#ifdef __ANDROID__
    std::optional<trg::TextFileSettings> on_screen_controller_;
    int touch_page_frame_ = 0;
#endif
    PlayAttemptDetector play_attempts_;
    PlayGate play_;
    ProblemDialog problem_;
    PlacementTracker placement_;
    int frames_ = 0;
    double play_started_ = 0.0;
    std::shared_ptr<InstallResult> outcome_;
    trg::Task install_;
    PackageBrowser browser_;
    std::string install_failure_;
    std::string install_failure_text_;
    PromptStyle prompts_installed_ = PromptStyle::kPlayStation;
    std::string mouse_capture_;  // the mouse binding row waiting for a button
    std::vector<DetectedController> controllers_;  // the Controls page's Controller Assignment rows
    std::chrono::steady_clock::time_point controllers_read_;
    int mouse_capture_frame_ = 0;
    bool xbox_available_ = false;
    std::vector<int> voice_languages_;
    bool safe_mode_installed_ = false;
    PatchAction patch_action_ = PatchAction::kPrompts;
    std::shared_ptr<PromptsResult> prompts_outcome_;
    trg::Task prompts_;
    bool skip_finish_save_ = false;
    bool game_process_started_ = false;
    std::vector<InstalledBuild> installed_builds_;
    std::string install_source_;
    PackageKind install_kind_ = PackageKind::kBase;
    PackageKind browser_install_kind_ = PackageKind::kBase;
    RemoveVersionDialog remove_dialog_;
    std::shared_ptr<RemoveBuildResult> removal_result_;
    const GameBuild* removing_build_ = nullptr;
    std::string replace_source_;
    std::shared_ptr<PickedDescriptor> install_descriptor_, replace_descriptor_;
#ifdef __ANDROID__
    PackageKind android_pick_kind_ = PackageKind::kBase;
    AndroidPick android_copy_; // kCopying while the activity copies a chosen folder into the app
    std::unique_ptr<AndroidStoragePage> storage_;
    uint64_t volumes_serial_ = 0;
    bool volumes_changed_ = false;
    enum class StorageJob { kNone, kAnalyze, kMove, kRefresh, kRemoveRetired } storage_job_ = StorageJob::kNone;
    std::shared_ptr<android::SourceAnalysis> analysis_;
    std::shared_ptr<android::storage::MoveResult> move_result_;
    MoveMeter move_meter_; // before storage_task_, whose thread writes it until the task is joined
    trg::Task storage_task_;
    std::shared_ptr<PickedDescriptor> offered_descriptor_;
    bool offered_folder_ = false;
    PackageKind offered_kind_ = PackageKind::kBase;
    std::filesystem::path folder_root_; // where the confirmed folder is copied for its installation
    std::optional<GameRoots> install_roots_; // the confirmed target, when it is not the active location
    bool install_target_pending_ = false;    // that target becomes the active location only after a validated install
    bool reinstall_elsewhere_ = false;       // Change Location: install again while the storage is absent
    bool open_reinstall_menu_ = false;
#endif
};

std::string FailureReport(const char* topic, const char* cause, const char* advice) {
    return std::string(topic) + ": " + cause + " " + advice;
}

DcpLauncherResult ReportLauncherFailure(const std::string& detail, bool software_tried) {
    std::fprintf(stderr, "Launcher: could not open its window (%s); the game was not started\n", detail.c_str());
    std::string text = detail + "\n\nThe game was not started.";
    if (!software_tried) {
        text += "\nTo open the launcher with software rendering, run this program with: --launcher --launcher-renderer software";
    }
    ShowNativeError(kPortTitle, text);
    return DCP_LAUNCHER_BLOCKED;
}

DcpLauncherResult ExplainInWindow(const char* topic, const char* cause, const char* advice, const DcpLauncherConfig& config) {
    LauncherHost host;
    HostOptions options;
    options.renderer = RequestedRenderer(config);
    RecordRendererAttempts(options, config);
    options.title = kPortTitle;
    options.width = 640;
    options.height = 300;
    options.min_width = 360;
    options.min_height = 220;
    if (!host.Open(options)) {
        std::fprintf(stderr, "%s\n", FailureReport(topic, cause, advice).c_str());
        ShowNativeError(kPortTitle, FailureReport(topic, cause, advice));
        return DCP_LAUNCHER_BLOCKED;
    }
    const trg::Fonts fonts = LauncherFonts(18.0f);
    const trg::Theme theme = LauncherTheme();
    ProblemDialog dialog;
    dialog.Show(cause, advice);
    host.BeginFrame();
    dialog.Draw(fonts, theme);
    host.EndFrame(theme.bg);
    host.Show();
    while (dialog.open() && host.WaitForFrame()) {
        host.BeginFrame();
        dialog.Draw(fonts, theme);
        host.EndFrame(theme.bg);
    }
    return DCP_LAUNCHER_BLOCKED;
}

// Play without the launcher on screen: the same checks, explained in a window of its own.
DcpLauncherResult PlayOrExplain(const DcpLauncherConfig& config, const LauncherSettings& settings) {
    localization::SetActiveLanguage(LauncherLanguageKey(settings, settings.Get(kTextLanguageKey, "english")));
    char cause[320] = "", advice[320] = "";
    if (config.check_graphics && !config.check_graphics(cause, sizeof(cause), advice, sizeof(advice))) {
        return ExplainInWindow("Graphics", cause, advice, config);
    }
    if (!SeparateGameProcess(config, settings)) {
        return DCP_LAUNCHER_PLAY;
    }
    std::string error;
    if (StartGameProcess(config, error)) {
        return DCP_LAUNCHER_GAME_STARTED;
    }
    return ExplainInWindow("Launcher", "Could not start the game.", TrValue(error).c_str(), config);
}

constexpr char kSavedPatchesFailed[] =
    "The saved Controller prompts or Arachnophobia Safe Mode could not be applied to the game files.";
constexpr char kSavedPatchesAdvice[] = "Open the launcher to change them, or see the log.";

// The saved patches are applied by the launcher when it opens; a run that does not open it applies them here.
DcpLauncherResult PlayWithSavedPatches(const DcpLauncherConfig& config, const LauncherSettings& settings,
                                       const GamePaths& paths, const GameCheck& check) {
    if (check.state == GameFileState::kValid && check.build) {
        const SavedPatchRun run =
            SyncSavedPatches(settings, paths.app0, *check.build, XboxPromptsPatch(), SpiderSafeModePatch());
        if (run.plan.apply) {
            Log("game patches (launcher not shown): prompts %s, arachnophobia safe mode %s, %s%s%s",
                PromptStyleKey(run.plan.prompts), run.plan.safe_mode ? "on" : "off", run.result.ok ? "applied" : "failed",
                run.result.detail.empty() ? "" : ": ", run.result.detail.c_str());
        }
        if (!run.result.ok) {
            return ExplainInWindow("Launcher", kSavedPatchesFailed, kSavedPatchesAdvice, config);
        }
    }
    return PlayOrExplain(config, settings);
}

} // namespace
} // namespace dcp

extern "C" DcpLauncherResult dcp_launcher_run(const DcpLauncherConfig* config) {
    using namespace dcp;
    const GamePaths paths{PathFromUtf8(config->app0 ? config->app0 : ""), PathFromUtf8(config->image_dir ? config->image_dir : "")};
    LauncherSettings settings(SettingsPath(*config));
    const GameCheck check = CheckAndLog(paths);
    const bool ready = check.state == GameFileState::kValid;
    const bool show_setting = settings.GetBool(kShowLauncherKey, true);
    const bool shift = ShiftHeldAtStart() || config->force_show != 0;
    if (!LauncherWanted(ready, show_setting, shift, config->skip_once != 0 && config->force_show == 0)) {
        Log("skipped (show_launcher %s%s)", show_setting ? "on" : "off", config->skip_once ? ", skip requested" : "");
        return PlayWithSavedPatches(*config, settings, paths, check);
    }
    Log("settings file %s", Utf8(settings.file()).c_str());
    Log("opening: %s%s%s", ready ? "game ready" : "game files not ready", show_setting ? ", show_launcher on" : "",
        shift ? ", Shift held or --launcher" : "");
    Log("startup: game renderer setting=%s", settings.Get(kRendererKey, kDefaultRenderer).c_str());

    LauncherApp app(*config, settings, paths, check);
    Outcome outcome = Outcome::kRunning;
    if (!app.Run(outcome)) {
        return ReportLauncherFailure(app.failure_text(), SoftwareRecovery(*config));
    }
    if (app.game_process_started()) {
        return DCP_LAUNCHER_GAME_STARTED;
    }
    return outcome == Outcome::kPlay ? DCP_LAUNCHER_PLAY : DCP_LAUNCHER_QUIT;
}

extern "C" int dcp_launcher_renderer_known(const char* value) {
#ifdef _WIN32
    constexpr bool windows = true;
#else
    constexpr bool windows = false;
#endif
    return value && dcp::ParseLauncherRenderer(value, windows) ? 1 : 0;
}
