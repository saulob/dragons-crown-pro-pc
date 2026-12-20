// SPDX-License-Identifier: GPL-2.0-or-later
// The video core's view of dcp.ini: read once at start, changed live by F11, the HUD keys and the Options menu.
// Readers load the atomics every frame.

#pragma once

#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL_scancode.h>

#include "trophies/trophy_notice.h"

namespace DcpSettings {

enum Feature : unsigned {
    RenderResolution = 1u << 0,
    TrueUltrawide = 1u << 1,
    VoiceLanguage = 1u << 2,
    UnlockGallery = 1u << 3,
    BossBattle = 1u << 4,
    AdvancedCamera = 1u << 5,
    AiCompanionCooking = 1u << 6,
    StopCookingTimer = 1u << 7,
    AllFeatures = (1u << 8) - 1,
};

struct Values {
    // Frame counter overlay: font size in percent and corner (0 top left, 1 top right, 2 bottom left, 3 bottom right).
    std::atomic<bool> show_fps{false};
    std::atomic<int> overlay_scale{100}, overlay_corner{1};
    // The Ping panel (Online Play only), below the frame counter. F3 switches it for the session; never saved here.
    std::atomic<bool> show_ping{false};
    std::atomic<int> display_mode{0};
    std::atomic<bool> vsync{true};
    std::atomic<int> presentation{0}; ///< DcpGraphics::Presentation: letterbox or stretch
    std::atomic<bool> fsr1{false};
    std::atomic<bool> rcas{true};
    std::atomic<int> rcas_strength{75};
    std::atomic<bool> smaa{false};
    std::string graphics_card; ///< exact Vulkan device name; empty: the first usable device. Set by Load() only
    std::atomic<int> renderer{0}; ///< DcpRenderer::Choice; read once at start
    std::atomic<int> anisotropy{0}; ///< 0: the game's own; 2, 4, 8 or 16 times
    // Set by the presenter: sharpening ran on the last frame, the game's image and the window it is shown in.
    std::atomic<bool> rcas_applied{false};
    std::atomic<int> image_width{0}, image_height{0}, window_width{0}, window_height{0};
    // The game window: size in pixels (0: the loader's size), 1-based monitor (dcp_displays.h), frame rate and render
    // resolution in the title.
    std::atomic<int> requested_width{0}, requested_height{0};
    std::atomic<int> monitor{1};
    std::atomic<bool> show_fps_title{false}, show_resolution_title{false};
    // Skip Intro, Japanese Menu Buttons, Unlock Gallery, the Skip Offers and the endgame unlocks as the file had them at
    // start; the loader applies them once, so the Options menu never changes these.
    std::atomic<bool> skip_intro{false}, japanese_menu_buttons{false}, unlock_gallery{false}, story_skip_offer{false},
        tutorial_skip_offer{false}, unlock_labyrinth{false}, unlock_ultimate_tower{false};
    // Read once at start: render_resolution and aspect_ratio as dcp.ini names them (Load() only), True Ultrawide, True
    // Aspect Ratio and Voice Language: voice_language as saved (-1 when absent or invalid) and the legacy
    // dcp_japanese_npc_voices (1 on).
    std::string render_resolution{"native"}, aspect_ratio{"16:9"};
    std::atomic<bool> true_ultrawide{false}, true_aspect_ratio{false};
    // The selected display's size, set when the window or the screen is known (0 until then): Automatic resolves
    // against it.
    std::atomic<int> display_width{0}, display_height{0};
    std::atomic<int> voice_language{-1}, legacy_japanese_npc_voices{0};
    // Whether the game's vibration requests reach the controllers; the pad reads it on every request.
    std::atomic<bool> controller_rumble{true};
    std::atomic<bool> nintendo_controls{false};
    // The launcher's Controller prompts choice (launcher-only): the port's overlays name buttons as the game shows them.
    std::atomic<bool> xbox_prompts{false};
    // Mouse Controls: the Options menu mirrors it for the running mouse input (dcp_mouse.h).
    std::atomic<bool> mouse_controls{true};
    std::atomic<int> mouse_sensitivity{100};
    std::atomic<int> mouse_pointer_mode{0}; // DcpPointerMode
    // Whether the Inn menu offers Boss Battle; read each time the Inn builds its menu.
    std::atomic<bool> enable_boss_battle{false};
    // AI Companion Cooking; the game reads it every camp frame.
    std::atomic<bool> ai_companion_cooking{false};
    // Stop Cooking Timer; the game reads it at every camp countdown step.
    std::atomic<bool> stop_cooking_timer{false};
    // Advanced Camera (src/advanced_camera_settings.h); the game reads both every simulation tick.
    std::atomic<int> camera_mode{0}, camera_zoom{0};
    // What the running game build supports (Feature bits), set by the loader.
    std::atomic<unsigned> features{AllFeatures};
    // Set by the window: the refresh rate of the display it opened on; 0 when unknown.
    std::atomic<double> display_refresh_hz{0.0};
    // Presentation pacing (driver.cpp). 0: Unlimited.
    std::atomic<int> frame_rate{60};
    // Port hotkeys as SDL scancodes (dcp_keys.h): the Cheats menu, the window mode switch, the Comms Wheel and Exit Game.
    std::atomic<int> menu_key{SDL_SCANCODE_F10}, window_mode_key{SDL_SCANCODE_F11}, comms_key{SDL_SCANCODE_T},
        exit_key{SDL_SCANCODE_F9}, character_highlight_key{SDL_SCANCODE_F7};
    // Character Highlight: the controller chord (character_highlight_core.h kChords); the on/off state is per player and never saved.
    std::atomic<int> character_highlight_chord{0};
    // Comms Wheel controller shortcut (dcp_comms.h kControllerShortcuts); default is View / Back + D-pad Up.
    std::atomic<int> comms_wheel_chord{0};
    // Whether L1 + R1 + Options held for two seconds closes the game (src/dcp_exit_shortcut.h); read at start.
    std::atomic<bool> controller_exit_shortcut{true};
    // Trophy notifications (src/trophies/trophy_notice.h); the overlay reads them every frame.
    std::atomic<bool> trophy_notifications{true}, trophy_sound{true};
    std::atomic<int> trophy_position{0}, trophy_duration{5}, trophy_size{100}, trophy_volume{70};
};

inline dcp::trophies::notice::Settings TrophyNotice(const Values& v) {
    dcp::trophies::notice::Settings s;
    s.enabled = v.trophy_notifications;
    s.position = dcp::trophies::notice::Position(v.trophy_position.load());
    s.duration_seconds = v.trophy_duration;
    s.size_percent = v.trophy_size;
    s.sound = v.trophy_sound;
    s.volume_percent = v.trophy_volume;
    return s;
}

inline void StoreTrophyNotice(Values& v, const dcp::trophies::notice::Settings& s) {
    v.trophy_notifications = s.enabled;
    v.trophy_position = int(s.position);
    v.trophy_duration = s.duration_seconds;
    v.trophy_size = s.size_percent;
    v.trophy_sound = s.sound;
    v.trophy_volume = s.volume_percent;
}

Values& Get();

/// Reads the file into `values`; a missing file, key or invalid value keeps what `values` holds. False when the
/// file cannot be read.
bool Read(const std::string& path, Values& values);
/// Read() into Get() and the file SaveDisplayMode() updates. Once, before the window and the renderer start.
void Load(const std::string& path);
/// Writes the display mode alone (F11); every other line of the file is kept.
bool SaveDisplayMode();

using Entries = std::vector<std::pair<std::string, std::string>>;
/// Writes the given keys as the Options menu changes them; every other line of the file is kept.
bool SaveEntries(const Entries& entries);
/// The folder of the file Load() read (the user folder); empty before Load().
std::string UserFolder();

/// One "key = value" line as the launcher's settings file reads it; false for comments and other lines.
bool ParseLine(const std::string& line, std::string& key, std::string& value);
/// "1", "on", "yes" and "true" are true, "0", "off", "no" and "false" are false; anything else is `fallback`.
bool ParseBool(const std::string& value, bool fallback);

} // namespace DcpSettings
