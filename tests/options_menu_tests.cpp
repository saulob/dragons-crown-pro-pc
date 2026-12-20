// Options menu tests: the L3 + R3 chord, the close gate, mutual exclusion with the cheat menu, stepping through rows,
// pages and choices, which settings apply live or after a restart, what is saved to dcp.ini, and that Online Play
// keeps the Cheats page locked. Logic and temporary files only: no window, no game files.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <vector>

#include "dcp_cheat_menu.h"
#include "dcp_frame_pacing.h"
#include "game_profile.h"
#include "net/online_version.h"
#include "dcp_menu_input.h"
#include "dcp_options_menu.h"
#include "dcp_options_online.h"
#include "localization/ui_text.h"
#include "runtime_cheats.h"
#include "runtime_online_page.h"
#include "private_temp.h"

namespace fs = std::filesystem;

namespace {

int failures = 0;

void Check(bool passed, const char* name) {
    if (!passed) {
        ++failures;
        std::printf("FAIL: %s\n", name);
    }
}

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string Source(const char* relative) {
    return ReadAll(fs::path(DCP_SOURCE_DIR) / relative);
}

bool Contains(const std::string& text, const std::string& what) {
    return text.find(what) != std::string::npos;
}

void WriteFile(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

constexpr uint32_t kL3 = 1u << 7;
constexpr uint32_t kR3 = 1u << 8;
constexpr uint32_t kOther = 1u << 1;

void TestChord() {
    dcp::menu::Chord chord(kL3 | kR3);
    Check(!chord.Poll(0), "neither button down does not press");
    Check(!chord.Poll(kL3), "only L3 down does not press");
    Check(chord.Poll(kL3 | kR3), "both together press");
    Check(!chord.Poll(kL3 | kR3), "a held chord presses only once");
    Check(!chord.Poll(kL3 | kR3 | kOther), "another button held alongside does not press again");
    Check(!chord.Poll(kR3), "letting go of one button is not a press");
    Check(!chord.Poll(kL3 | kR3), "pressing it back before a full release does not press");
    Check(!chord.Poll(0), "letting go of both is not a press");
    Check(chord.Poll(kL3 | kR3), "pressing again after a full release presses again");

    dcp::menu::Chord other(kL3 | kR3);
    Check(!other.Poll(kOther) && !other.Poll(kOther | kL3) && !other.Poll(kOther | kR3),
          "unrelated bits and one of the pair do not press");
    Check(other.Poll(kOther | kL3 | kR3), "unrelated bits set alongside the pair still press");
    Check(!other.Poll(kOther), "releasing the pair keeps unrelated bits from pressing");

    dcp::menu::Chord first_poll(kL3 | kR3);
    Check(first_poll.Poll(kL3 | kR3), "a chord already down at the first poll presses once");
    Check(!first_poll.Poll(kL3 | kR3), "and not again while held");
}

void TestToggleAndMutualExclusion() {
    using dcp::menu::ToggleAction;
    using dcp::menu::TogglePress;
    Check(TogglePress(false, false, false) == ToggleAction::Open, "a closed menu opens");
    Check(TogglePress(false, true, false) == ToggleAction::Close, "an open menu closes");
    Check(TogglePress(false, true, true) == ToggleAction::Close, "an open menu closes even when something else is up");
    Check(TogglePress(true, false, false) == ToggleAction::None, "a held key does not open");
    Check(TogglePress(true, true, false) == ToggleAction::None, "a held key does not close");
    Check(TogglePress(false, false, true) == ToggleAction::None, "the menu stays away from another menu or dialog");

    // The Options menu is busy while the cheat menu is open, and the cheat menu while the Options menu is.
    const bool cheat_open = true, options_open = false;
    Check(TogglePress(false, options_open, cheat_open) == ToggleAction::None, "F1 does not open over the cheat menu");
    Check(dcp::cheats::MenuKeyPress(false, false, false, true) == dcp::cheats::MenuKeyAction::None,
          "F10 does not open over the Options menu");
    Check(dcp::cheats::MenuKeyPress(false, false, true, false) == dcp::cheats::MenuKeyAction::Close,
          "F10 still closes its own menu");

    const std::string overlay = Source("gpu/shim/dcp_overlay.cpp");
    Check(Contains(overlay, "const bool busy = text_entry_active || choice_active || loading || options_open;"),
          "the cheat key treats the Options menu as busy");
    Check(Contains(overlay, "const bool busy = cheat_open || text_entry_active || choice_active || loading;"),
          "the Options menu treats the cheat menu and the game's dialogs as busy");
    Check(Contains(overlay, "return cheat_open || options_open || text_entry_active || choice_active;"),
          "an open Options menu captures the game's input");
}

void TestCloseGate() {
    dcp::menu::CloseGate gate;
    Check(!gate.Step(false, 0.0), "the gate does nothing before a close is requested");
    gate.Request();
    Check(gate.requested(), "a request is remembered");
    Check(!gate.Step(true, 1.0), "the menu stays while something it received is held");
    Check(!gate.Step(true, 1.5), "and while it is still held after half the timeout");
    Check(gate.Step(false, 1.6), "it goes once everything is released");

    dcp::menu::CloseGate stuck;
    stuck.Request();
    Check(!stuck.Step(true, 10.0), "the wait starts at the first step");
    Check(stuck.Step(true, 10.0 + dcp::menu::kReleaseTimeoutSeconds), "a button never released times out");

    Check(dcp::menu::InputReleased(false, 0.0, 1.0) && !dcp::menu::InputReleased(true, 0.5, 1.0),
          "InputReleased follows what is held and the wait");
    Check(dcp::cheats::kReleaseTimeoutSeconds == dcp::menu::kReleaseTimeoutSeconds,
          "the cheat menu shares the release timeout");
}

void TestStepping() {
    using namespace dcp::menu;
    Check(WrapIndex(0, 5, -1) == 4, "rows wrap backward from the first");
    Check(WrapIndex(4, 5, 1) == 0, "rows wrap forward from the last");
    Check(WrapIndex(2, 5, 1) == 3 && WrapIndex(2, 5, -1) == 1, "rows move one in the middle");
    Check(WrapIndex(0, 0, 1) == 0, "no rows stay at 0");
    Check(WrapIndex(0, int(DcpOptions::kPages.size()), -1) == int(DcpOptions::kPages.size()) - 1,
          "pages wrap backward from the first");
    Check(WrapIndex(int(DcpOptions::kPages.size()) - 1, int(DcpOptions::kPages.size()), 1) == 0,
          "pages wrap forward from the last");

    Check(StepChoice(1, 4, 1) == 2 && StepChoice(1, 4, -1) == 0, "a choice steps one either way");
    Check(StepChoice(0, 4, -1) == 0 && StepChoice(3, 4, 1) == 3, "a choice stops at the ends");
    Check(StepChoice(-1, 4, 1) == 0 && StepChoice(-1, 4, -1) == 0, "an unknown value steps to the first choice");
    Check(StepChoice(0, 0, 1) == -1, "no choices is -1");

    Check(NextChoiceWrapping(0, 2) == 1 && NextChoiceWrapping(1, 2) == 0, "cycling flips a toggle");
    Check(NextChoiceWrapping(3, 4) == 0 && NextChoiceWrapping(-1, 4) == 0, "cycling wraps and recovers from unknown");
    Check(NextChoiceWrapping(0, 0) == -1, "cycling no choices is -1");

    Check(ScrollToShow(0, 0, 5, 20) == 0, "a selection at the top shows the top");
    Check(ScrollToShow(5, 0, 5, 20) == 1, "scrolling down keeps the selection in view");
    Check(ScrollToShow(19, 0, 5, 20) == 15, "the last row ends the list");
    Check(ScrollToShow(2, 10, 5, 20) == 2, "scrolling up keeps the selection in view");
    Check(ScrollToShow(3, 0, 5, 5) == 0 && ScrollToShow(3, 7, 8, 5) == 0, "a list that fits does not scroll");
}

void TestSettingsTable() {
    using namespace DcpOptions;
    std::string keys;
    for (const Setting& setting : kSettings) {
        const std::string key = setting.key;
        Check(keys.find("|" + key + "|") == std::string::npos, "every setting has its own dcp.ini key");
        keys += "|" + key + "|";
        Check(!key.starts_with("cheat"), "the Options menu saves no cheat");
        Check(!setting.choices.empty() && setting.label[0] && setting.help[0], "every setting is labelled and has choices");
    }
    for (const char* launcher_only : {"window_width", "window_height", "monitor", "graphics_card", "text_language",
                                      "controller_prompts", "arachnophobia_safe_mode", "allow_overlay_programs"}) {
        Check(keys.find(std::string("|") + launcher_only + "|") == std::string::npos,
              "launcher-only settings are not offered");
    }

    int restart = 0;
    for (const Setting& setting : kSettings) {
        restart += setting.apply == Apply::Restart;
    }
    Check(restart == 15 && SettingOf(Id::TextureFiltering).apply == Apply::Restart &&
              SettingOf(Id::Renderer).apply == Apply::Restart && SettingOf(Id::RenderResolution).apply == Apply::Restart &&
              SettingOf(Id::AspectRatio).apply == Apply::Restart && SettingOf(Id::TrueUltrawide).apply == Apply::Restart &&
              SettingOf(Id::TrueAspectRatio).apply == Apply::Restart &&
              SettingOf(Id::VoiceLanguage).apply == Apply::Restart &&
              SettingOf(Id::FrameRate).apply == Apply::Restart && SettingOf(Id::SkipIntro).apply == Apply::Restart &&
              SettingOf(Id::JapaneseMenuButtons).apply == Apply::Restart &&
              SettingOf(Id::StorySkipOffer).apply == Apply::Restart &&
              SettingOf(Id::TutorialSkipOffer).apply == Apply::Restart &&
              SettingOf(Id::UnlockGallery).apply == Apply::Restart &&
              SettingOf(Id::UnlockLabyrinth).apply == Apply::Restart &&
              SettingOf(Id::UnlockUltimateTower).apply == Apply::Restart,
          "the renderer, the render shape, texture filtering, the frame rate, Voice Language, Skip Intro, the menu "
          "buttons, the skip offers, Unlock Gallery and the endgame unlocks are the settings read once");
    for (const Id live : {Id::DisplayMode, Id::VSync, Id::Presentation, Id::Upscaling, Id::Sharpening,
                          Id::SharpeningStrength, Id::AntiAliasing, Id::FrameRateInTitle, Id::ResolutionInTitle,
                          Id::FrameCounter}) {
        Check(SettingOf(live).apply == Apply::Live, "the settings read every frame apply at once");
    }

    for (const Choice& rate : SettingOf(Id::FrameRate).choices) {
        Check(DcpFramePacing::ParseFrameRate(std::string(rate.value)) == std::stoi(std::string(rate.value)),
              "every frame rate choice is a mode the video core accepts");
        Check(std::string(rate.label).find("Experimental") == std::string::npos, "frame rate choices carry no Experimental");
    }
    Check(std::string(SettingOf(Id::FrameRate).choices[1].label) == "60 FPS (Original)" &&
              std::string(SettingOf(Id::FrameRate).choices[7].label) == "Unlimited",
          "frame rate labels");
    Check(SettingOf(Id::TextureFiltering).choices.size() == DcpGraphics::Anisotropy.size(),
          "texture filtering offers the video core's values");
}

fs::path MakeTemporaryFolder() {
    fs::path folder = fs::temp_directory_path() / "dcp_options_menu_tests";
    fs::remove_all(folder);
    fs::create_directories(folder);
    return folder;
}

void TestPersistence(const fs::path& folder) {
    using namespace DcpOptions;
    const fs::path file = folder / "dcp.ini";
    WriteFile(file,
              "# my comment\nwindow_width = 1600\nshow_launcher = 1\nvsync = 1\nanisotropy = 0\nframe_rate = 60\n"
              "# trailing comment\nfuture_setting = keep me\n");
    DcpSettings::Load(file.string());
    auto& live = DcpSettings::Get();
    Options options(live);

    Check(!options.RestartPending(), "nothing waits for a restart at the start");
    Check(options.Shown(Id::VSync) == "1" && options.Shown(Id::FrameRate) == "60", "the menu shows the loaded values");

    Outcome outcome = options.Choose(Id::VSync, "0");
    Check(outcome.changed && outcome.saved && !live.vsync, "a live setting changes the value the game reads");
    Check(!options.RestartPending() && !options.Pending(Id::VSync), "a live setting never waits for a restart");

    outcome = options.Choose(Id::TextureFiltering, "8");
    Check(outcome.changed && outcome.saved, "a restart setting is saved");
    Check(live.anisotropy == 0, "a restart setting leaves the value the game reads alone");
    Check(options.Shown(Id::TextureFiltering) == "8" && options.Pending(Id::TextureFiltering) &&
              options.RestartPending(),
          "a restart setting shows as chosen and waits for the restart");

    outcome = options.Choose(Id::FrameRate, "144");
    Check(outcome.changed && live.frame_rate == 60 && options.Pending(Id::FrameRate),
          "the frame rate is saved and applies at the next start");
    Check(!options.Choose(Id::FrameRate, "144").changed, "choosing what is shown changes nothing");
    Check(!options.Choose(Id::FrameRate, "77").changed && !options.Choose(Id::VSync, "maybe").changed,
          "a value that is not a choice is refused");

    options.Choose(Id::FrameRate, "60");
    Check(!options.Pending(Id::FrameRate) && options.RestartPending(),
          "choosing the running value again clears its pending change");
    options.Choose(Id::TextureFiltering, "0");
    Check(!options.RestartPending(), "no pending change is left once every restart setting is back");

    options.Choose(Id::TextureFiltering, "4");
    options.Choose(Id::DisplayMode, "borderless");
    options.Choose(Id::Presentation, "stretch");
    options.Choose(Id::Upscaling, "1");
    options.Choose(Id::Sharpening, "0");
    options.Choose(Id::SharpeningStrength, "40");
    options.Choose(Id::AntiAliasing, "1");
    options.Choose(Id::FrameRateInTitle, "1");
    options.Choose(Id::ResolutionInTitle, "1");
    options.Choose(Id::FrameCounter, "1");
    Check(live.display_mode == DcpGraphics::Borderless && live.presentation == DcpGraphics::Stretch && live.fsr1 &&
              !live.rcas && live.rcas_strength == 40 && live.smaa && live.show_fps_title &&
              live.show_resolution_title && live.show_fps,
          "every live setting reaches the value the game reads");

    const std::string text = ReadAll(file);
    Check(Contains(text, "# my comment\n") && Contains(text, "# trailing comment\n") &&
              Contains(text, "window_width = 1600\n") && Contains(text, "show_launcher = 1\n") &&
              Contains(text, "future_setting = keep me\n"),
          "comments and settings the menu does not own are kept");
    Check(Contains(text, "vsync = 0\n") && Contains(text, "anisotropy = 4\n") && Contains(text, "frame_rate = 60\n") &&
              Contains(text, "display_mode = borderless\n") && Contains(text, "presentation = stretch\n") &&
              Contains(text, "rcas_strength = 40\n") && Contains(text, "show_fps = 1\n"),
          "the changes are written under the launcher's keys");

    DcpSettings::Values restarted;
    Check(DcpSettings::Read(file.string(), restarted), "the saved file reads back");
    Check(restarted.vsync == false && restarted.anisotropy == 4 && restarted.frame_rate == 60 &&
              restarted.display_mode == DcpGraphics::Borderless && restarted.presentation == DcpGraphics::Stretch &&
              restarted.fsr1 && !restarted.rcas && restarted.rcas_strength == 40 && restarted.smaa &&
              restarted.show_fps_title && restarted.show_resolution_title && restarted.show_fps,
          "a restart starts with what the menu saved");

    Check(DcpSettings::SaveDisplayMode(), "F11's save still works");
    Check(Contains(ReadAll(file), "display_mode = borderless\n"), "F11 saves the display mode the menu set");
}

void TestSkipOffers(const fs::path& folder) {
    using namespace DcpOptions;
    int story = 0, tutorial = 0;
    for (const Setting& setting : kSettings) {
        story += setting.page == Page::Gameplay && std::string(setting.label) == "Story Skip Offer";
        tutorial += setting.page == Page::Gameplay && std::string(setting.label) == "Tutorial Skip Offer";
    }
    Check(story == 1 && tutorial == 1, "each skip offer is in the Gameplay page exactly once");

    const std::string launcher = Source("launcher/settings.h");
    const std::string defaults = Source("launcher/settings.cpp");
    for (const Id id : {Id::StorySkipOffer, Id::TutorialSkipOffer}) {
        const Setting& setting = SettingOf(id);
        Check(Contains(launcher, std::string("= \"") + setting.key + "\";"), "the key is the launcher's");
        Check(setting.apply == Apply::Restart && setting.choices.size() == 2, "a skip offer is a restart-required Off/On");
        Check(Current(DcpSettings::Values{}, id) == "0", "a skip offer is Off by default");
    }
    Check(Contains(defaults, "{kStorySkipOfferKey, \"0\"}") && Contains(defaults, "{kTutorialSkipOfferKey, \"0\"}"),
          "the launcher's defaults are Off");

    const fs::path file = folder / "skip.ini";
    WriteFile(file, "# keep\nstory_skip_offer = 0\nfuture_setting = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    live.story_skip_offer = false;
    live.tutorial_skip_offer = false;
    Options options(live);

    Outcome outcome = options.Choose(Id::StorySkipOffer, "1");
    Check(outcome.changed && outcome.saved && options.Pending(Id::StorySkipOffer) && options.RestartPending(),
          "a skip offer waits for the restart");
    Check(!live.story_skip_offer && options.Shown(Id::StorySkipOffer) == "1", "and the running game keeps its value");
    outcome = options.Choose(Id::TutorialSkipOffer, "1");
    Check(outcome.changed && !live.tutorial_skip_offer, "the tutorial offer behaves the same");

    const std::string text = ReadAll(file);
    Check(Contains(text, "story_skip_offer = 1\n") && Contains(text, "tutorial_skip_offer = 1\n") &&
              Contains(text, "# keep\n") && Contains(text, "future_setting = 1\n"),
          "the offers are saved under the launcher's keys and the rest of the file is kept");
    DcpSettings::Values restarted;
    Check(DcpSettings::Read(file.string(), restarted) && restarted.story_skip_offer && restarted.tutorial_skip_offer,
          "a restart reads what the menu saved");

    DcpSettings::Values untouched;
    ApplyLive(untouched, Id::StorySkipOffer, "1");
    ApplyLive(untouched, Id::TutorialSkipOffer, "1");
    Check(!untouched.story_skip_offer && !untouched.tutorial_skip_offer, "nothing applies a skip offer live");

    const std::string menu = Source("gpu/shim/dcp_options_menu.h") + Source("gpu/shim/dcp_options_menu.cpp");
    Check(!Contains(menu, "skip_offers") && !Contains(menu, "guest"), "the menu does not reach the skip offer hooks");
    Check(Contains(Source("gpu/shim/dcp_settings.cpp"), "key == \"story_skip_offer\"") &&
              !Contains(Source("gpu/shim/dcp_options_menu.cpp"), "story_skip_offer"),
          "the skip offers have one reader and one table row");
}

void TestSkipIntro(const fs::path& folder) {
    using namespace DcpOptions;
    int rows = 0;
    size_t intro = 0, frame_rate = 0, position = 0;
    for (const Setting& setting : kSettings) {
        if (setting.page != Page::Gameplay) continue;
        rows += std::string(setting.label) == "Skip Intro";
        intro = std::string(setting.label) == "Skip Intro" ? position : intro;
        frame_rate = setting.id == Id::FrameRate ? position : frame_rate;
        ++position;
    }
    Check(rows == 1 && intro < frame_rate, "Skip Intro is in the Gameplay page exactly once, before the frame rate");

    const Setting& setting = SettingOf(Id::SkipIntro);
    Check(std::string(setting.key) == "skip_intro" && Contains(Source("launcher/settings.h"), "kSkipIntroKey[] = \"skip_intro\";"),
          "the key is the launcher's");
    Check(setting.apply == Apply::Restart && setting.choices.size() == 2, "Skip Intro is a restart-required Off/On");
    Check(Current(DcpSettings::Values{}, Id::SkipIntro) == "0", "Skip Intro is Off by default");
    Check(Contains(Source("launcher/settings.cpp"), "{kSkipIntroKey, \"0\"}"), "the launcher's default is Off");

    const fs::path file = folder / "intro.ini";
    WriteFile(file, "# keep\nfuture_setting = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    live.skip_intro = false;
    Options options(live);
    const Outcome outcome = options.Choose(Id::SkipIntro, "1");
    Check(outcome.changed && outcome.saved && options.Pending(Id::SkipIntro) && options.RestartPending(),
          "Skip Intro waits for the restart");
    Check(!live.skip_intro && options.Shown(Id::SkipIntro) == "1", "and the running game keeps its value");

    const std::string text = ReadAll(file);
    Check(Contains(text, "skip_intro = 1\n") && Contains(text, "# keep\n") && Contains(text, "future_setting = 1\n"),
          "it is saved under the launcher's key and the rest of the file is kept");
    DcpSettings::Values restarted;
    Check(DcpSettings::Read(file.string(), restarted) && restarted.skip_intro, "a restart reads what the menu saved");

    DcpSettings::Values untouched;
    ApplyLive(untouched, Id::SkipIntro, "1");
    Check(!untouched.skip_intro, "nothing applies Skip Intro live");
    Check(Contains(Source("gpu/shim/dcp_settings.cpp"), "key == \"skip_intro\"") &&
              !Contains(Source("gpu/shim/dcp_options_menu.cpp"), "skip_intro"),
          "Skip Intro has one reader and one table row");
}

void TestUnlockGallery(const fs::path& folder) {
    using namespace DcpOptions;
    int rows = 0;
    size_t gallery = 0, tutorial = 0, position = 0;
    for (const Setting& setting : kSettings) {
        if (setting.page != Page::Gameplay) continue;
        rows += std::string(setting.label) == "Unlock Gallery";
        gallery = setting.id == Id::UnlockGallery ? position : gallery;
        tutorial = setting.id == Id::TutorialSkipOffer ? position : tutorial;
        ++position;
    }
    Check(rows == 1 && gallery == tutorial + 1, "Unlock Gallery is in the Gameplay page exactly once, after the skip offers");

    const Setting& setting = SettingOf(Id::UnlockGallery);
    Check(std::string(setting.key) == "unlock_gallery" &&
              Contains(Source("launcher/settings.h"), "kUnlockGalleryKey[] = \"unlock_gallery\";"),
          "the key is the launcher's");
    Check(std::string(setting.help) ==
              "Unlocks all Gallery content while enabled without changing save progress.",
          "the help text says it does not change the save");
    Check(setting.apply == Apply::Restart && setting.choices.size() == 2, "Unlock Gallery is a restart-required Off/On");
    Check(Current(DcpSettings::Values{}, Id::UnlockGallery) == "0", "Unlock Gallery is Off by default");
    Check(Contains(Source("launcher/settings.cpp"), "{kUnlockGalleryKey, \"0\"}"), "the launcher's default is Off");

    const fs::path file = folder / "gallery.ini";
    WriteFile(file, "# keep\nfuture_setting = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    live.unlock_gallery = false;
    Options options(live);
    const Outcome outcome = options.Choose(Id::UnlockGallery, "1");
    Check(outcome.changed && outcome.saved && options.Pending(Id::UnlockGallery) && options.RestartPending(),
          "Unlock Gallery waits for the restart");
    Check(!live.unlock_gallery && options.Shown(Id::UnlockGallery) == "1", "and the running game keeps its value");

    const std::string text = ReadAll(file);
    Check(Contains(text, "unlock_gallery = 1\n") && Contains(text, "# keep\n") && Contains(text, "future_setting = 1\n"),
          "it is saved under the launcher's key and the rest of the file is kept");
    DcpSettings::Values restarted;
    Check(DcpSettings::Read(file.string(), restarted) && restarted.unlock_gallery, "a restart reads what the menu saved");

    DcpSettings::Values untouched;
    ApplyLive(untouched, Id::UnlockGallery, "1");
    Check(!untouched.unlock_gallery, "nothing applies Unlock Gallery live");
    Check(Contains(Source("gpu/shim/dcp_settings.cpp"), "key == \"unlock_gallery\"") &&
              !Contains(Source("gpu/shim/dcp_options_menu.cpp"), "unlock_gallery"),
          "Unlock Gallery has one reader and one table row");
}

// Enable Boss Battle: one live Off/On Gameplay row, Off by default, offered only where Boss Battle is installed; F1
// tells the runtime, which reads it each time the Inn builds its menu.
// The endgame unlocks: two independent restart-required Off/On Gameplay rows after Enable Boss Battle, on every build,
// saved under the launcher's keys and read once by the loader.
void TestEndgameUnlocks(const fs::path& folder) {
    using namespace DcpOptions;
    size_t labyrinth = 0, ultimate = 0, boss = 0, position = 0;
    int rows = 0;
    for (const Setting& setting : kSettings) {
        rows += std::string(setting.label) == "Unlock Labyrinth of Chaos" ||
                std::string(setting.label) == "Unlock Ultimate + Tower of Mirages";
        if (setting.page != Page::Gameplay) continue;
        labyrinth = setting.id == Id::UnlockLabyrinth ? position : labyrinth;
        ultimate = setting.id == Id::UnlockUltimateTower ? position : ultimate;
        boss = setting.id == Id::EnableBossBattle ? position : boss;
        ++position;
    }
    Check(rows == 2 && labyrinth == boss + 1 && ultimate == labyrinth + 1,
          "the endgame unlocks are two Gameplay rows right after Enable Boss Battle");
    for (const Id id : {Id::UnlockLabyrinth, Id::UnlockUltimateTower}) {
        const Setting& setting = SettingOf(id);
        Check(setting.apply == Apply::Restart && setting.choices.size() == 2 && setting.feature == 0,
              "each is a restart-required Off/On offered on every build");
        Check(Current(DcpSettings::Values{}, id) == "0", "each is Off by default");
    }
    Check(std::string(SettingOf(Id::UnlockLabyrinth).key) == "unlock_labyrinth" &&
              std::string(SettingOf(Id::UnlockUltimateTower).key) == "unlock_ultimate_tower" &&
              Contains(Source("launcher/settings.h"), "kUnlockLabyrinthKey[] = \"unlock_labyrinth\";") &&
              Contains(Source("launcher/settings.h"), "kUnlockUltimateTowerKey[] = \"unlock_ultimate_tower\";") &&
              Contains(Source("launcher/settings.cpp"), "{kUnlockLabyrinthKey, \"0\"}") &&
              Contains(Source("launcher/settings.cpp"), "{kUnlockUltimateTowerKey, \"0\"}"),
          "the keys and the Off defaults are the launcher's");

    const fs::path file = folder / "endgame.ini";
    WriteFile(file, "# keep\nfuture_setting = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    live.unlock_labyrinth = false;
    live.unlock_ultimate_tower = false;
    Options options(live);
    const Outcome outcome = options.Choose(Id::UnlockLabyrinth, "1");
    Check(outcome.changed && outcome.saved && options.Pending(Id::UnlockLabyrinth) && options.RestartPending() &&
              !options.Pending(Id::UnlockUltimateTower),
          "Unlock Labyrinth of Chaos waits for the restart and leaves Ultimate + Tower alone");
    Check(!live.unlock_labyrinth && options.Shown(Id::UnlockLabyrinth) == "1" && options.Shown(Id::UnlockUltimateTower) == "0",
          "the running game keeps its values");
    const std::string text = ReadAll(file);
    Check(Contains(text, "unlock_labyrinth = 1\n") && !Contains(text, "unlock_ultimate_tower") && Contains(text, "# keep\n"),
          "only the chosen key is saved and the rest of the file is kept");
    DcpSettings::Values restarted;
    Check(DcpSettings::Read(file.string(), restarted) && restarted.unlock_labyrinth && !restarted.unlock_ultimate_tower,
          "a restart reads Labyrinth on and Ultimate + Tower off");

    WriteFile(file, "unlock_ultimate_tower = 1\n");
    DcpSettings::Values tower;
    Check(DcpSettings::Read(file.string(), tower) && tower.unlock_ultimate_tower && !tower.unlock_labyrinth,
          "Ultimate + Tower on does not turn the Labyrinth setting on");

    DcpSettings::Values untouched;
    ApplyLive(untouched, Id::UnlockLabyrinth, "1");
    ApplyLive(untouched, Id::UnlockUltimateTower, "1");
    Check(!untouched.unlock_labyrinth && !untouched.unlock_ultimate_tower, "nothing applies them live");
    Check(Contains(Source("src/loader.c"), "endgame_unlocks_wanted(dcp_endgame_unlocks(settings_file))") &&
              !Contains(Source("gpu/shim/dcp_options_menu.cpp"), "unlock_labyrinth") &&
              !Contains(Source("gpu/shim/dcp_options_menu.cpp"), "unlock_ultimate_tower"),
          "the loader reads them once; the menu only saves them");
}

void TestMouseControls(const fs::path& folder) {
    using namespace DcpOptions;
    const Setting& setting = SettingOf(Id::MouseControls);
    Check(setting.page == Page::Controls && setting.apply == Apply::Live && setting.choices.size() == 2 &&
              std::string(setting.key) == "mouse_controls" && setting.feature == 0,
          "Mouse Controls is one live Off/On row in the Controls page");
    Check(Current(DcpSettings::Values{}, Id::MouseControls) == "1", "it reads On by default");
    const fs::path file = folder / "mouse.ini";
    WriteFile(file, "# keep\nmouse_controls = off\n");
    DcpSettings::Values seeded;
    Check(DcpSettings::Read(file.string(), seeded) && !seeded.mouse_controls, "the saved value seeds what F1 shows");
    WriteFile(file, "mouse_controls = maybe\n");
    DcpSettings::Values malformed;
    Check(DcpSettings::Read(file.string(), malformed) && malformed.mouse_controls, "a malformed value reads On");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    Options options(live);
    Check(options.Choose(Id::MouseControls, "0").changed && !live.mouse_controls && !options.RestartPending(),
          "Off takes effect at once, with no restart");
    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    const size_t change = menu.find("outcome.changed && id == DcpOptions::Id::MouseControls");
    Check(change != std::string::npos && menu.find("dcp_mouse_set_enabled(dcp_mouse_global()", change) < change + 160,
          "F1 tells the mouse input when the setting changes");
    live.mouse_controls = true;

    const Setting& sensitivity = SettingOf(Id::MouseSensitivity);
    Check(sensitivity.page == Page::Controls && sensitivity.apply == Apply::Live && sensitivity.choices.size() == 36 &&
              std::string(sensitivity.key) == "mouse_pointer_sensitivity" && sensitivity.choices.front().value == "25" &&
              sensitivity.choices.back().value == "200" && sensitivity.choices[15].value == "100",
          "Mouse Sensitivity is one live 25% to 200% row in 5% steps");
    Check(Current(DcpSettings::Values{}, Id::MouseSensitivity) == "100", "it reads 100 by default");
    WriteFile(file, "mouse_pointer_sensitivity = 333\n");
    DcpSettings::Values clamped;
    Check(DcpSettings::Read(file.string(), clamped) && clamped.mouse_sensitivity == 200, "a saved value above the range clamps");
    WriteFile(file, "mouse_pointer_sensitivity = fast\n");
    DcpSettings::Values malformed_sensitivity;
    Check(DcpSettings::Read(file.string(), malformed_sensitivity) && malformed_sensitivity.mouse_sensitivity == 100,
          "a malformed value reads 100");
    for (const char* bad : {"150x", "99999999999"}) {
        WriteFile(file, std::string("mouse_pointer_sensitivity = ") + bad + "\n");
        DcpSettings::Values game_rule;
        Check(DcpSettings::Read(file.string(), game_rule) && game_rule.mouse_sensitivity == 100,
              "F1 rejects a value the game rejects");
    }
    WriteFile(file, "mouse_pointer_sensitivity = 150\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& now = DcpSettings::Get();
    Options menu_options(now);
    Check(menu_options.Shown(Id::MouseSensitivity) == "150", "F1 shows the saved value");
    const Outcome stepped = menu_options.Step(Id::MouseSensitivity, 1);
    Check(stepped.changed && now.mouse_sensitivity == 155 && !menu_options.RestartPending(), "Right adds 5% at once");
    Check(menu_options.Step(Id::MouseSensitivity, -1).changed && now.mouse_sensitivity == 150, "Left takes 5% off");
    Check(menu_options.Choose(Id::MouseSensitivity, "25").changed && now.mouse_sensitivity == 25, "the minimum is 25%");
    now.mouse_sensitivity = 100;
    const std::string sensitivity_menu = Source("gpu/shim/dcp_options_menu.cpp");
    const size_t sensitivity_change = sensitivity_menu.find("outcome.changed && id == DcpOptions::Id::MouseSensitivity");
    Check(sensitivity_change != std::string::npos &&
              sensitivity_menu.find("dcp_mouse_set_sensitivity(dcp_mouse_global()", sensitivity_change) < sensitivity_change + 200,
          "F1 tells the mouse input when the sensitivity changes");
}

void TestEnableBossBattle(const fs::path& folder) {
    using namespace DcpOptions;
    int rows = 0;
    size_t boss = 0, gallery = 0, position = 0;
    for (const Setting& setting : kSettings) {
        rows += std::string(setting.label) == "Enable Boss Battle";
        if (setting.page != Page::Gameplay) continue;
        boss = setting.id == Id::EnableBossBattle ? position : boss;
        gallery = setting.id == Id::UnlockGallery ? position : gallery;
        ++position;
    }
    const Setting& setting = SettingOf(Id::EnableBossBattle);
    Check(rows == 1 && boss == gallery + 1 && setting.page == Page::Gameplay && setting.apply == Apply::Live &&
              setting.choices.size() == 2 && std::string(setting.key) == "enable_boss_battle" &&
              setting.feature == DcpSettings::BossBattle,
          "Enable Boss Battle is one live Off/On Gameplay row after Unlock Gallery, for builds with Boss Battle");
    Check(Contains(setting.help, "Applies the next time the Inn menu opens"), "its help says when it applies");
    Check(Current(DcpSettings::Values{}, Id::EnableBossBattle) == "0", "it is Off by default");
    Check(Contains(Source("launcher/settings.h"), "kEnableBossBattleKey[] = \"enable_boss_battle\";") &&
              Contains(Source("launcher/settings.cpp"), "{kEnableBossBattleKey, \"0\"}"),
          "the key and the default are the launcher's");

    const fs::path file = folder / "boss_battle.ini";
    WriteFile(file, "# keep\nenable_boss_battle = 1\n");
    DcpSettings::Values seeded;
    Check(DcpSettings::Read(file.string(), seeded) && seeded.enable_boss_battle, "the saved launcher value seeds F1");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    Options options(live);
    const Outcome outcome = options.Choose(Id::EnableBossBattle, "0");
    Check(outcome.changed && outcome.saved && !live.enable_boss_battle && !options.Pending(Id::EnableBossBattle),
          "Off takes effect without a restart");
    Check(Contains(ReadAll(file), "enable_boss_battle = 0\n") && Contains(ReadAll(file), "# keep\n"), "and is saved");
    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    const size_t change = menu.find("outcome.changed && id == DcpOptions::Id::EnableBossBattle");
    Check(change != std::string::npos && menu.find("boss_battle_set_enabled(", change) < change + 160,
          "F1 tells the runtime when the setting changes");
    Check(Contains(Source("src/loader.c"), "boss_battle_set_enabled(dcp_enable_boss_battle(settings_file));"),
          "the loader seeds the runtime from the file");
}

void TestAiCompanionCooking(const fs::path& folder) {
    using namespace DcpOptions;
    size_t cooking = 0, ultimate = 0, position = 0;
    for (const Setting& setting : kSettings) {
        if (setting.page != Page::Gameplay) continue;
        cooking = setting.id == Id::AiCompanionCooking ? position : cooking;
        ultimate = setting.id == Id::UnlockUltimateTower ? position : ultimate;
        ++position;
    }
    const Setting& setting = SettingOf(Id::AiCompanionCooking);
    Check(cooking == ultimate + 1 && setting.apply == Apply::Live && setting.choices.size() == 2 &&
              std::string(setting.key) == "ai_companion_cooking" && setting.feature == DcpSettings::AiCompanionCooking &&
              std::string(setting.help) == "Allow AI-controlled companions to prepare and serve food during cooking camps.",
          "AI Companion Cooking is one live Off/On Gameplay row, for builds with verified camp sites");
    Check(Current(DcpSettings::Values{}, Id::AiCompanionCooking) == "0", "AI Companion Cooking is Off by default");
    Check(Contains(Source("launcher/settings.cpp"), "{kAiCompanionCookingKey, \"0\"}"), "the launcher default is Off");

    const fs::path file = folder / "ai_cooking.ini";
    WriteFile(file, "ai_companion_cooking = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    Check(live.ai_companion_cooking, "the saved launcher value seeds F1");
    Options options(live);
    const Outcome outcome = options.Choose(Id::AiCompanionCooking, "0");
    Check(outcome.changed && outcome.saved && !live.ai_companion_cooking && !options.Pending(Id::AiCompanionCooking),
          "Off takes effect without a restart");
    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    const size_t change = menu.find("outcome.changed && id == DcpOptions::Id::AiCompanionCooking");
    Check(change != std::string::npos && menu.find("ai_cooking_set_enabled(", change) < change + 160,
          "F1 tells the game when AI Companion Cooking changes");
    Check(Contains(Source("src/loader.c"), "ai_cooking_set_enabled(dcp_ai_companion_cooking(settings_file));"),
          "the loader seeds AI Companion Cooking from the file");
}

void TestStopCookingTimer(const fs::path& folder) {
    using namespace DcpOptions;
    size_t timer = 0, cooking = 0, position = 0;
    for (const Setting& setting : kSettings) {
        if (setting.page != Page::Gameplay) continue;
        timer = setting.id == Id::StopCookingTimer ? position : timer;
        cooking = setting.id == Id::AiCompanionCooking ? position : cooking;
        ++position;
    }
    const Setting& setting = SettingOf(Id::StopCookingTimer);
    Check(timer == cooking + 1 && setting.apply == Apply::Live && setting.choices.size() == 2 &&
              std::string(setting.choices[0].value) == "0" && std::string(setting.choices[1].value) == "1" &&
              std::string(setting.key) == "stop_cooking_timer" && setting.feature == DcpSettings::StopCookingTimer &&
              std::string(setting.label) == "Stop Cooking Timer" &&
              std::string(setting.help) ==
                  "Stops the cooking countdown, allowing you to cook at your own pace. Turn it off to resume the countdown.",
          "Stop Cooking Timer is one live Off/On Gameplay row after AI Companion Cooking");
    for (const Setting& other : kSettings)
        Check(other.id == Id::StopCookingTimer || std::string(other.key) != "stop_cooking_timer", "the row is not duplicated");
    Check(Current(DcpSettings::Values{}, Id::StopCookingTimer) == "0", "Stop Cooking Timer is Off by default");
    Check(Contains(Source("launcher/settings.cpp"), "{kStopCookingTimerKey, \"0\"}"), "the launcher default is Off");

    const fs::path file = folder / "stop_cooking_timer.ini";
    WriteFile(file, "stop_cooking_timer = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    Check(live.stop_cooking_timer, "the saved launcher value seeds F1");
    Options options(live);
    const Outcome outcome = options.Choose(Id::StopCookingTimer, "0");
    Check(outcome.changed && outcome.saved && !live.stop_cooking_timer && !options.Pending(Id::StopCookingTimer),
          "Off takes effect without a restart");
    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    const size_t change = menu.find("outcome.changed && id == DcpOptions::Id::StopCookingTimer");
    Check(change != std::string::npos && menu.find("cooking_timer_set_enabled(", change) < change + 160,
          "F1 tells the game when Stop Cooking Timer changes");
    Check(Contains(Source("src/loader.c"), "cooking_timer_set_enabled(dcp_stop_cooking_timer(settings_file));"),
          "the loader seeds Stop Cooking Timer from the file");
    const std::string launcher = Source("launcher/launcher.cpp");
    const size_t ai_row = launcher.find("\"AI Companion Cooking\"");
    Check(ai_row != std::string::npos && launcher.find("\"Stop Cooking Timer\"", ai_row) != std::string::npos,
          "the launcher's Gameplay page offers it after AI Companion Cooking");
    Check(Contains(Source("launcher/localization/pt_br_ui_text.cpp"), "Stop Cooking Timer\tParar cronômetro do cooking"),
          "the launcher text is translated");
}

void TestTrophyNotifications(const fs::path& folder) {
    using namespace DcpOptions;
    namespace notice = dcp::trophies::notice;
    const Id ids[] = {Id::TrophyNotifications, Id::TrophyPosition, Id::TrophyDuration,
                      Id::TrophySize,          Id::TrophySound,    Id::TrophyVolume};
    int rows = 0;
    for (const Setting& setting : kSettings) {
        rows += setting.page == Page::Trophies;
    }
    bool live = true, keyed = true, defaults_offered = true;
    const DcpSettings::Values fresh;
    for (const Id id : ids) {
        const Setting& setting = SettingOf(id);
        live = live && setting.apply == Apply::Live && setting.page == Page::Trophies && setting.feature == 0;
        keyed = keyed && notice::IsSettingKey(setting.key);
        defaults_offered = defaults_offered && ChoiceIndex(setting, Current(fresh, id)) >= 0;
        for (const Choice& choice : setting.choices) {
            keyed = keyed && notice::IsValidSetting(setting.key, choice.value);
        }
    }
    Check(rows == 6 && live && keyed, "six live Trophies rows under the launcher's keys, every choice one the game accepts");
    Check(defaults_offered, "each default is one of the row's choices");
    Check(Current(fresh, Id::TrophyNotifications) == "1" && Current(fresh, Id::TrophyPosition) == "top_right" &&
              Current(fresh, Id::TrophyDuration) == "5" && Current(fresh, Id::TrophySize) == "100" &&
              Current(fresh, Id::TrophySound) == "1" && Current(fresh, Id::TrophyVolume) == "70",
          "the game's defaults: On, Top Right, 5 s, 100%, sound On at 70%");
    Check(SettingOf(Id::TrophyPosition).choices.size() == std::size(notice::kPositions) &&
              SettingOf(Id::TrophyDuration).choices.size() == 8 && SettingOf(Id::TrophySize).choices.size() == 4,
          "positions, durations 3 to 10 s and the four sizes");

    const fs::path old_file = folder / "trophy_old.ini";
    WriteFile(old_file, "# keep\nvsync = 1\n");
    DcpSettings::Values old_values;
    Check(DcpSettings::Read(old_file.string(), old_values) && DcpSettings::TrophyNotice(old_values).enabled &&
              old_values.trophy_duration == 5 && old_values.trophy_volume == 70,
          "an older dcp.ini without the keys reads as the defaults");

    const fs::path bad_file = folder / "trophy_bad.ini";
    WriteFile(bad_file, "trophy_notifications = 0\ntrophy_notification_position = sideways\n"
                        "trophy_notification_duration = 42\ntrophy_notification_size = 90\n"
                        "trophy_notification_sound = no\ntrophy_notification_volume = 35\n");
    DcpSettings::Values bad;
    Check(DcpSettings::Read(bad_file.string(), bad) && !bad.trophy_notifications && !bad.trophy_sound &&
              bad.trophy_position == 0 && bad.trophy_duration == 5 && bad.trophy_size == 100 && bad.trophy_volume == 35,
          "invalid values fall back to the defaults, valid ones are kept");

    const fs::path file = folder / "trophy.ini";
    WriteFile(file, "# keep\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& values = DcpSettings::Get();
    Options options(values);
    Outcome outcome = options.Choose(Id::TrophyPosition, "bottom_center");
    Check(outcome.changed && outcome.saved && !options.RestartPending() &&
              DcpSettings::TrophyNotice(values).position == notice::Position::kBottomCenter,
          "a new position applies at once");
    outcome = options.Step(Id::TrophyDuration, 1);
    Check(outcome.changed && values.trophy_duration == 6, "durations step by one second");
    outcome = options.Choose(Id::TrophyVolume, "35");
    Check(outcome.changed && values.trophy_volume == 35 && DcpSettings::TrophyNotice(values).volume_percent == 35,
          "the volume applies at once");
    Check(!options.Choose(Id::TrophySize, "90").changed && values.trophy_size == 100, "a size that is not offered is refused");
    outcome = options.Choose(Id::TrophyNotifications, "0");
    Check(outcome.changed && !values.trophy_notifications, "notifications turn Off at once");
    const std::string saved = ReadAll(file);
    Check(Contains(saved, "trophy_notification_position = bottom_center\n") &&
              Contains(saved, "trophy_notification_duration = 6\n") && Contains(saved, "trophy_notification_volume = 35\n") &&
              Contains(saved, "trophy_notifications = 0\n") && Contains(saved, "# keep\n"),
          "F1 saves under the launcher's keys and keeps the rest of the file");
    notice::Settings defaults;
    DcpSettings::StoreTrophyNotice(values, defaults);
    Check(DcpSettings::UserFolder() == folder.string() || fs::path(DcpSettings::UserFolder()) == folder,
          "the user folder is the folder of dcp.ini (the optional trophy_sound.wav)");

    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    Check(Contains(menu, "rows.push_back({Kind::TrophyTest, 0});") && Contains(menu, "DcpTrophyOverlay::RequestTest(state.trophy_test)"),
          "the Trophies page ends with the Test Trophy Notification row");
    Check(std::size(kTrophyTests) == 5 && kTrophyTests[4].value == "all", "a test of each grade and of all four");
}

void TestNintendoControls(const fs::path& folder) {
    using namespace DcpOptions;
    int rows = 0;
    for (const Setting& setting : kSettings) {
        rows += std::string(setting.label).find("Nintendo") != std::string::npos;
    }
    const Setting& setting = SettingOf(Id::NintendoControls);
    Check(rows == 1 && setting.page == Page::Controls && setting.apply == Apply::Live && setting.choices.size() == 2 &&
              std::string(setting.key) == "nintendo_controls" && std::string(setting.label) == "Nintendo Controls" && setting.feature == 0,
          "Nintendo Controls is one live Off/On row in the Controls page for every build");
    Check(std::string(setting.help).size() < 140, "its description is short");
    Check(Current(DcpSettings::Values{}, Id::NintendoControls) == "0", "it reads Off by default");
    Check(Current(DcpSettings::Values{}, Id::JapaneseMenuButtons) == "0" && SettingOf(Id::JapaneseMenuButtons).apply == Apply::Restart,
          "Japanese Menu Buttons stays its own restart-required row");

    const fs::path file = folder / "nintendo.ini";
    const auto read = [&](const char* text, DcpSettings::Values& values) {
        WriteFile(file, text);
        return DcpSettings::Read(file.string(), values);
    };
    DcpSettings::Values seeded;
    Check(read("# keep\nnintendo_controls = 1\n", seeded) && seeded.nintendo_controls && !seeded.japanese_menu_buttons &&
              Current(seeded, Id::NintendoControls) == "1",
          "the saved launcher value seeds what F1 shows, apart from Japanese Menu Buttons");
    DcpSettings::Values legacy_on, legacy_off, global_wins, global_first, nothing;
    Check(read("nintendo_controls_p3 = 1\n", legacy_on) && legacy_on.nintendo_controls, "a per-player key that is On turns it On");
    Check(read("nintendo_controls_p1 = 0\nnintendo_controls_p2 = 0\n", legacy_off) && !legacy_off.nintendo_controls,
          "per-player keys that are Off leave it Off");
    Check(read("nintendo_controls_p2 = 1\nnintendo_controls = 0\n", global_wins) && !global_wins.nintendo_controls,
          "the global key wins over a per-player key, whatever the order");
    Check(read("nintendo_controls = 1\nnintendo_controls_p2 = 0\n", global_first) && global_first.nintendo_controls,
          "the global key wins when it comes first");
    Check(read("controller_rumble = 1\n", nothing) && !nothing.nintendo_controls, "a file without the key leaves it Off");

    WriteFile(file, "# keep\nnintendo_controls = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    Options options(live);
    Check(options.Shown(Id::NintendoControls) == "1", "F1 reads the current runtime state");
    Outcome outcome = options.Choose(Id::NintendoControls, "0");
    Check(outcome.changed && outcome.saved && !live.nintendo_controls && !options.RestartPending() && !live.japanese_menu_buttons,
          "On to Off takes effect at once and leaves Japanese Menu Buttons alone");
    outcome = options.Choose(Id::NintendoControls, "1");
    Check(outcome.changed && live.nintendo_controls && Contains(ReadAll(file), "nintendo_controls = 1\n") &&
              Contains(ReadAll(file), "# keep\n"),
          "Off to On takes effect at once and is saved under the launcher's key");
    live.nintendo_controls = false;

    const std::string pad = Source("src/runtime_pad.c");
    Check(Contains(pad, "pad_button(&pad_map.entries[i])") &&
              Contains(Source("src/loader.c"), "runtime_pad_set_nintendo_controls(dcp_nintendo_controls(settings_file));"),
          "the pad reads the one shared state on every sample and the launcher value seeds it at start");
}

void TestControllerRumble(const fs::path& folder) {
    using namespace DcpOptions;
    int rows = 0;
    for (const Setting& setting : kSettings) {
        rows += std::string(setting.label) == "Controller Rumble";
    }
    const Setting& setting = SettingOf(Id::ControllerRumble);
    Check(rows == 1 && setting.page == Page::Controls && setting.apply == Apply::Live && setting.choices.size() == 2 &&
              std::string(setting.key) == "controller_rumble" && setting.feature == 0,
          "Controller Rumble is one live Off/On row in the Controls page for every build");
    Check(Current(DcpSettings::Values{}, Id::ControllerRumble) == "1", "it reads On by default");

    const fs::path file = folder / "rumble.ini";
    WriteFile(file, "# keep\ncontroller_rumble = 0\n");
    DcpSettings::Values seeded;
    Check(DcpSettings::Read(file.string(), seeded) && !seeded.controller_rumble &&
              Current(seeded, Id::ControllerRumble) == "0",
          "the saved launcher value seeds what F1 shows");

    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    live.controller_rumble = true;
    Options options(live);
    Check(options.Shown(Id::ControllerRumble) == "1", "F1 reads the current runtime state");
    Outcome outcome = options.Choose(Id::ControllerRumble, "0");
    Check(outcome.changed && outcome.saved && !live.controller_rumble && !options.Pending(Id::ControllerRumble) &&
              !options.RestartPending() && options.Shown(Id::ControllerRumble) == "0",
          "On to Off takes effect at once, with no restart");
    outcome = options.Choose(Id::ControllerRumble, "1");
    Check(outcome.changed && live.controller_rumble && options.Shown(Id::ControllerRumble) == "1",
          "Off to On takes effect at once");
    live.controller_rumble = false;
    Check(options.Shown(Id::ControllerRumble) == "0", "F1 follows the runtime state when something else changed it");
    Check(Contains(ReadAll(file), "controller_rumble = 1\n") && Contains(ReadAll(file), "# keep\n"),
          "like every Options row it saves under the launcher's key and keeps the rest of the file");
    live.controller_rumble = true;

    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    const size_t change = menu.find("outcome.changed && id == DcpOptions::Id::ControllerRumble");
    Check(change != std::string::npos && menu.find("runtime_pad_rumble_changed();", change) < change + 120,
          "F1 tells the pad when the setting changes");
    const std::string pad = Source("src/runtime_pad.c");
    const size_t vibration = pad.find("static ABI int32_t pad_vibration(");
    const size_t end = pad.find("return 0;", vibration);
    Check(pad.find("if (g && dcpgpu_controller_rumble()) SDL_RumbleGamepad(", vibration) < end &&
              pad.find("SDL_RumbleGamepad(") == pad.find("SDL_RumbleGamepad(", pad.find("dcpgpu_controller_rumble()", vibration)) &&
              !Contains(pad, "static int rumble_enabled"),
          "the pad reads the one shared state on every request, for every slot");
    const size_t changed = pad.find("void runtime_pad_rumble_changed(void) {");
    Check(changed != std::string::npos && pad.find("SDL_RumbleGamepad(slots[i].gamepad,0,0,0)", changed) < changed + 400,
          "switching Off stops a rumble in progress on every connected pad");
    Check(Contains(Source("src/loader.c"), "runtime_pad_set_rumble(dcp_controller_rumble(settings_file));") &&
              Contains(pad, "dcpgpu_set_controller_rumble(enabled);"),
          "the launcher value still seeds the same state at start");
    Check(Contains(pad, "if (dcpgpu_overlay_captures_input()) return; /* settings menu open: neutral input */"),
          "input handling is as before");
    const std::string portuguese = Source("launcher/localization/pt_br_ui_text.cpp");
    Check(Contains(portuguese, "Controller Rumble\tVibração do controle\n"), "the Portuguese (Brazil) label is present");
}

void TestJapaneseMenuButtons(const fs::path& folder) {
    using namespace DcpOptions;
    int rows = 0;
    for (const Setting& setting : kSettings) {
        rows += std::string(setting.label) == "Japanese Menu Buttons";
    }
    Check(rows == 1 && SettingOf(Id::JapaneseMenuButtons).page == Page::Controls,
          "Japanese Menu Buttons is in the Controls page exactly once, and not in Gameplay");
    Check(Contains(Source("gpu/shim/dcp_options_menu.cpp"), "if (page == Page::Controls) {\n        for (const DcpOptions::Setting& setting"),
          "the Controls page lists its settings before the hotkeys");

    const Setting& setting = SettingOf(Id::JapaneseMenuButtons);
    Check(std::string(setting.key) == "japanese_menu_buttons" &&
              Contains(Source("launcher/settings.h"), "kJapaneseMenuButtonsKey[] = \"japanese_menu_buttons\";"),
          "the key is the launcher's");
    Check(setting.apply == Apply::Restart && setting.choices.size() == 2, "it is a restart-required Off/On");
    Check(Current(DcpSettings::Values{}, Id::JapaneseMenuButtons) == "0", "it is Off by default");
    Check(Contains(Source("launcher/settings.cpp"), "{kJapaneseMenuButtonsKey, \"0\"}"), "the launcher's default is Off");

    const fs::path file = folder / "buttons.ini";
    WriteFile(file, "# keep\nfuture_setting = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    live.japanese_menu_buttons = false;
    Options options(live);
    const Outcome outcome = options.Choose(Id::JapaneseMenuButtons, "1");
    Check(outcome.changed && outcome.saved && options.Pending(Id::JapaneseMenuButtons) && options.RestartPending(),
          "it waits for the restart");
    Check(!live.japanese_menu_buttons && options.Shown(Id::JapaneseMenuButtons) == "1", "and the running game keeps its value");

    const std::string text = ReadAll(file);
    Check(Contains(text, "japanese_menu_buttons = 1\n") && Contains(text, "# keep\n") && Contains(text, "future_setting = 1\n"),
          "it is saved under the launcher's key and the rest of the file is kept");
    DcpSettings::Values restarted;
    Check(DcpSettings::Read(file.string(), restarted) && restarted.japanese_menu_buttons && !restarted.skip_intro,
          "a restart reads what the menu saved and nothing else");

    DcpSettings::Values untouched;
    ApplyLive(untouched, Id::JapaneseMenuButtons, "1");
    Check(!untouched.japanese_menu_buttons, "nothing applies it live");
    Check(Contains(Source("gpu/shim/dcp_settings.cpp"), "key == \"japanese_menu_buttons\"") &&
              !Contains(Source("gpu/shim/dcp_options_menu.cpp"), "japanese_menu_buttons"),
          "it has one reader and one table row");
}

// Every key the launcher stores is an Options row or is named here as launcher-only.
void TestLauncherParity() {
    using namespace DcpOptions;
    const std::string launcher = Source("launcher/settings.h") + Source("launcher/online_settings.h");
    std::vector<std::string> launcher_keys;
    std::istringstream lines(launcher);
    for (std::string line; std::getline(lines, line);) {
        const size_t at = line.find("Key[] = \"");
        if (line.find("inline constexpr char k") == std::string::npos || at == std::string::npos) {
            continue;
        }
        const size_t begin = at + 9;
        launcher_keys.push_back(line.substr(begin, line.find('"', begin) - begin));
    }
    Check(launcher_keys.size() > 30, "the launcher's keys are read from its header");

    const std::vector<std::string> launcher_only = {
        "show_launcher",
        "window_width",
        "window_height",
        "monitor",
        "graphics_card",
        "text_language",
        "launcher_language",
        "detailed_logging",
        "controller_prompts",
        "arachnophobia_safe_mode",
        "allow_overlay_programs",
        "mouse_steam_deck_trackpad",
        "touchscreen_mode",
        "launcher_x",
        "launcher_y",
        "launcher_width",
        "launcher_height",
        "launcher_maximized",
        "launcher_fullscreen",
        "online_enabled",
        "online_name",
        "online_udp_port",
        "online_stun",
        "online_connection_test_port",
        "show_ping",
        "show_in_lobby", "early_story_online", "share_boss_battle_statistics", "share_device_diagnostics",
        "quad_list_route", "android_performance_hints",
        "leaderboards_notice", "leaderboard_participation",
        "dcp_japanese_npc_voices",
        "controller_exit_shortcut",
        "keyboard_player",
        "controller_assignments",
        "controller_character_highlight",
        "controller_comms_wheel"};
    const auto has = [](const std::vector<std::string>& list, const std::string& key) {
        return std::find(list.begin(), list.end(), key) != list.end();
    };
    std::vector<std::string> row_keys;
    for (const Setting& setting : kSettings) {
        row_keys.push_back(setting.key);
    }
    for (const std::string& key : launcher_keys) {
        Check(has(row_keys, key) != has(launcher_only, key), ("the launcher key " + key + " is a row or launcher-only").c_str());
    }
    for (const std::string& key : row_keys) {
        Check(has(launcher_keys, key), ("the row key " + key + " is the launcher's").c_str());
    }
    for (const std::string& key : launcher_only) {
        Check(has(launcher_keys, key), ("the launcher-only key " + key + " is still the launcher's").c_str());
    }
}

void TestRendererRow(const fs::path& folder) {
    using namespace DcpOptions;
    const Setting& setting = SettingOf(Id::Renderer);
    Check(std::string(setting.key) == "renderer" && setting.page == Page::Graphics && setting.apply == Apply::Restart &&
              setting.feature == 0,
          "Renderer is a restart-required Graphics row on every build");
    const size_t renderers = DcpRenderer::Direct3D11Available ? 6 : 5;
    Check(setting.choices.size() == renderers && setting.choices[0].value == "auto" &&
              setting.choices[0].label == "Auto (Recommended)" && setting.choices[1].value == "vulkan13" &&
              setting.choices[2].value == "vulkan12" && setting.choices[2].label == "Vulkan 1.2 (Experimental)" &&
              setting.choices[3].value == "vulkan11" && setting.choices[3].label == "Vulkan 1.1 (Experimental)" &&
              setting.choices[4].value == "opengl" && setting.choices[4].label == "OpenGL (Experimental)",
          "Renderer offers Auto, Vulkan 1.3, 1.2 and 1.1, OpenGL, and Direct3D 11 only on Windows");
    const std::string launcher = Source("launcher/settings.h");
    for (const Choice& choice : setting.choices) {
        Check(DcpRenderer::ChoiceKeys[size_t(DcpRenderer::ParseChoice(choice.value))] == choice.value,
              "every renderer choice is a value the video core parses");
        Check(Contains(launcher, "{\"" + std::string(choice.value) + "\","), "every renderer choice is the launcher's");
    }

    // A file from before Renderer and Vulkan Compatibility were merged: any write folds the retired key into
    // renderer, keeping the Vulkan level it named.
    const fs::path legacy = folder / "renderer_legacy.ini";
    WriteFile(legacy, "# keep\nrenderer = vulkan\nvulkan_compatibility = vulkan12\nvsync = 1\n");
    DcpSettings::Load(legacy.string());
    Check(DcpSettings::Get().renderer == DcpRenderer::Vulkan12 && Options(DcpSettings::Get()).Shown(Id::Renderer) == "vulkan12",
          "the menu shows the Vulkan level the old file asked for");
    Check(DcpSettings::SaveEntries({{"vsync", "0"}}), "an unrelated setting saves");
    const std::string folded = ReadAll(legacy);
    Check(Contains(folded, "renderer = vulkan12\n") && !Contains(folded, "vulkan_compatibility") &&
              Contains(folded, "vsync = 0\n") && Contains(folded, "# keep\n"),
          "the retired key becomes renderer = vulkan12 and its line goes");
    WriteFile(legacy, "renderer = auto\nvulkan_compatibility = vulkan11\n");
    DcpSettings::Load(legacy.string());
    Options legacy_options(DcpSettings::Get());
    legacy_options.Choose(Id::Renderer, "opengl");
    const std::string chosen = ReadAll(legacy);
    Check(Contains(chosen, "renderer = opengl\n") && !Contains(chosen, "vulkan_compatibility"),
          "choosing a renderer drops the retired key and keeps the choice");
    for (const char* legacy_renderer : {"opengl", "d3d11"}) {
        WriteFile(legacy, std::string("renderer = ") + legacy_renderer + "\nvulkan_compatibility = vulkan12\n");
        DcpSettings::Values kept;
        Check(DcpSettings::Read(legacy.string(), kept) &&
                  kept.renderer == (std::string(legacy_renderer) == "opengl" || DcpRenderer::Direct3D11Available
                                        ? DcpRenderer::ParseChoice(legacy_renderer)
                                        : DcpRenderer::Auto),
              "OpenGL and Direct3D 11 stay as the old file named them");
    }
    WriteFile(legacy, "renderer = vulkan9\n");
    DcpSettings::Values invalid;
    Check(DcpSettings::Read(legacy.string(), invalid) && invalid.renderer == DcpRenderer::Auto, "an invalid renderer is Auto");
    DcpSettings::Values defaults;
    Check(defaults.renderer == DcpRenderer::Auto, "Auto is the default");

    const fs::path file = folder / "renderer.ini";
    WriteFile(file, "# keep\nrenderer = vulkan13\nfuture_setting = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    Options options(live);
    Check(options.Shown(Id::Renderer) == "vulkan13", "the menu shows the renderer the file names");

    const Outcome outcome = options.Choose(Id::Renderer, "opengl");
    Check(outcome.changed && outcome.saved && options.Pending(Id::Renderer) && options.RestartPending(),
          "choosing a renderer saves it and waits for the restart");
    Check(live.renderer == DcpRenderer::Vulkan13 && options.Shown(Id::Renderer) == "opengl",
          "the running renderer is left alone");
    const std::string text = ReadAll(file);
    Check(Contains(text, "renderer = opengl\n") && Contains(text, "# keep\n") && Contains(text, "future_setting = 1\n"),
          "it is saved under the launcher's key and the rest of the file is kept");
    DcpSettings::Values restarted;
    Check(DcpSettings::Read(file.string(), restarted) && restarted.renderer == DcpRenderer::OpenGL,
          "a restart reads what the menu saved");

    DcpSettings::Values untouched;
    ApplyLive(untouched, Id::Renderer, "opengl");
    Check(untouched.renderer == DcpRenderer::Auto, "nothing switches the renderer live");
#ifdef _WIN32
    Check(setting.choices[5].value == "d3d11" && setting.choices[5].label == "Direct3D 11 (Experimental)",
          "Direct3D 11 is named in full");
    const Outcome direct3d = options.Choose(Id::Renderer, "d3d11");
    Check(direct3d.changed && direct3d.saved && options.RestartPending(), "Direct3D 11 waits for the restart too");
    Check(live.renderer == DcpRenderer::Vulkan13, "and leaves the running renderer alone");
    DcpSettings::Values restarted_d3d11;
    Check(Contains(ReadAll(file), "renderer = d3d11\n") && DcpSettings::Read(file.string(), restarted_d3d11) &&
              restarted_d3d11.renderer == DcpRenderer::Direct3D11,
          "the same key holds it");
#endif
    for (const char* level : {"vulkan12", "vulkan11"}) {
        const Outcome chosen_level = options.Choose(Id::Renderer, level);
        DcpSettings::Values restarted_level;
        Check(chosen_level.saved && options.RestartPending() && DcpSettings::Read(file.string(), restarted_level) &&
                  DcpRenderer::ChoiceKeys[restarted_level.renderer] == level,
              "a Vulkan level saves under renderer and waits for the restart");
    }
    options.Choose(Id::Renderer, "vulkan13");
    Check(!options.Pending(Id::Renderer) && !options.RestartPending(), "choosing the running renderer clears the wait");
    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    Check(!Contains(menu, "renderer") && !Contains(menu, "Renderer"), "the menu code has no renderer switch of its own");
}

void TestRenderShapeRows(const fs::path& folder) {
    using namespace DcpOptions;
    const std::string resolution_source = Source("launcher/resolution.c");
    Check(SettingOf(Id::RenderResolution).choices.size() == DcpGraphics::RenderResolutionKeys.size(),
          "Render resolution offers the launcher's resolutions");
    size_t index = 0;
    for (const Choice& choice : SettingOf(Id::RenderResolution).choices) {
        Check(choice.value == DcpGraphics::RenderResolutionKeys[index++] &&
                  Contains(resolution_source, "{\"" + std::string(choice.value) + "\", \"" + std::string(choice.label) + "\","),
              "every render resolution choice is one the launcher lists, with its name");
    }
    Check(SettingOf(Id::AspectRatio).choices.size() == DcpGraphics::AspectRatios.size() + 1 &&
              SettingOf(Id::AspectRatio).choices[0].value == DcpGraphics::AutoAspectRatioKey &&
              std::string_view(SettingOf(Id::AspectRatio).choices[0].label) == "Automatic (Match Display)",
          "Aspect Ratio offers Automatic first, then the launcher's shapes");
    index = 0;
    for (const Choice& choice : SettingOf(Id::AspectRatio).choices.subspan(1)) {
        const DcpGraphics::AspectRatio& aspect = DcpGraphics::AspectRatios[index++];
        Check(choice.value == aspect.key &&
                  Contains(resolution_source, "{\"" + std::string(choice.value) + "\", \"" + std::string(choice.label) + "\", " +
                                                  std::to_string(aspect.width) + ", " + std::to_string(aspect.height) + "}"),
              "every aspect ratio choice is a shape the launcher lists, with its name and size");
    }
    Check(Contains(Source("launcher/options.cpp"),
                   "(static_cast<long>(height) * aspect.width * 2 + aspect.height) / (2 * aspect.height)"),
          "the window width an aspect ratio saves is the launcher's formula");
    Check(DcpGraphics::WindowWidthFor(1080, DcpGraphics::ParseAspectRatio("16:9")) == 1920 &&
              DcpGraphics::WindowWidthFor(1080, DcpGraphics::ParseAspectRatio("21:9")) == 2520 &&
              DcpGraphics::WindowWidthFor(1080, DcpGraphics::ParseAspectRatio("32:9")) == 3840 &&
              DcpGraphics::WindowWidthFor(1080, DcpGraphics::ParseAspectRatio("16:10")) == 1728 &&
              DcpGraphics::WindowWidthFor(1080, DcpGraphics::ParseAspectRatio("4:3")) == 1440 &&
              DcpGraphics::WindowWidthFor(1080, DcpGraphics::ParseAspectRatio("5:4")) == 1350,
          "window widths follow the aspect ratio");
    Check(DcpGraphics::WiderThanOriginal(DcpGraphics::ParseAspectRatio("21:9")) &&
              DcpGraphics::WiderThanOriginal(DcpGraphics::ParseAspectRatio("32:9")) &&
              !DcpGraphics::WiderThanOriginal(DcpGraphics::ParseAspectRatio("16:9")) &&
              !DcpGraphics::WiderThanOriginal(DcpGraphics::ParseAspectRatio("16:10")) &&
              !DcpGraphics::WiderThanOriginal(DcpGraphics::ParseAspectRatio("4:3")),
          "True Ultrawide applies to the shapes wider than 16:9");
    for (const DcpGraphics::AspectRatio& aspect : DcpGraphics::AspectRatios) {
        const bool narrow = aspect.key == "16:10" || aspect.key == "4:3" || aspect.key == "5:4";
        Check(DcpGraphics::NarrowerThanOriginal(aspect) == narrow, "True Aspect Ratio applies to the shapes narrower than 16:9");
        const bool wide = aspect.key == "21:9" || aspect.key == "32:9";
        Check(FitsShape(Id::TrueAspectRatio, aspect.key) == narrow && FitsShape(Id::TrueUltrawide, aspect.key) == wide,
              "a narrow shape offers True Aspect Ratio, a wide one True Ultrawide, 16:9 neither");
        Check(FitsShape(Id::AspectRatio, aspect.key) && FitsShape(Id::CameraZoom, aspect.key), "the other rows fit every shape");
    }
    Check(!FitsShape(Id::TrueAspectRatio, "2:1") && !FitsShape(Id::TrueUltrawide, "2:1"), "an unknown shape is 16:9");

    struct Screen {
        int width, height;
        std::string_view shape;
        int window_width;
    };
    const Screen screens[] = {{1920, 1080, "16:9", 1920}, {1280, 800, "16:10", 1728}, {1024, 768, "4:3", 1440},
                              {1280, 1024, "5:4", 1350},  {3440, 1440, "21:9", 2520}, {5120, 1440, "32:9", 3840},
                              {0, 0, "16:9", 1920}};
    for (const Screen& screen : screens) {
        DcpSettings::Values display;
        display.display_width = screen.width;
        display.display_height = screen.height;
        Check(ResolvedShape("auto", display) == screen.shape && ResolvedShape(screen.shape, display) == screen.shape,
              "Automatic is the display's shape and a named shape is itself");
        Check(ResolvedShape("21:9", display) == "21:9" && ResolvedShape("16:9", display) == "16:9",
              "a fixed shape ignores the display");
        const bool narrow = DcpGraphics::NarrowerThanOriginal(DcpGraphics::ParseAspectRatio(screen.shape));
        const bool wide = DcpGraphics::WiderThanOriginal(DcpGraphics::ParseAspectRatio(screen.shape));
        Check(FitsShape(Id::TrueAspectRatio, ResolvedShape("auto", display)) == narrow &&
                  FitsShape(Id::TrueUltrawide, ResolvedShape("auto", display)) == wide,
              "the rows follow the resolved shape under Automatic");
    }
    Check(Contains(Source("launcher/launcher.cpp"),
                   "\"Keeps the game's proportions and shows more of the stage above and below. Screens with a fixed picture stay \"\n"
                   "    \"16:9 with black bars. Off squeezes the 16:9 picture into the shape. Available with 16:10, 4:3 and 5:4.\";") &&
              std::string_view(SettingOf(Id::TrueAspectRatio).help) ==
                  "Keeps the game's proportions and shows more of the stage above and below. Screens with a fixed picture stay "
                  "16:9 with black bars. Off squeezes the 16:9 picture into the shape. Available with 16:10, 4:3 and 5:4.",
          "True Aspect Ratio reads the same here and in the launcher");
    Check(DcpGraphics::ParseRenderResolution("8K") == "native" && DcpGraphics::ParseAspectRatio("2:1").key == "16:9",
          "an unknown resolution or shape is the original one");

    const fs::path file = folder / "shape.ini";
    WriteFile(file, "# keep\nwindow_height = 1080\nwindow_width = 1920\nfuture_setting = 1\n");
    DcpSettings::Load(file.string());
    DcpSettings::Values& live = DcpSettings::Get();
    Options options(live);
    Check(options.Shown(Id::AspectRatio) == "16:9" && options.Shown(Id::RenderResolution) == "native" &&
              options.Shown(Id::TrueUltrawide) == "0" && options.Shown(Id::TrueAspectRatio) == "0" &&
              options.Shown(Id::VoiceLanguage) == "default",
          "the new rows start at the launcher's defaults");

    const Outcome outcome = options.Choose(Id::AspectRatio, "21:9");
    Check(outcome.changed && outcome.saved && options.Pending(Id::AspectRatio) && live.aspect_ratio == "16:9",
          "an aspect ratio waits for the restart");
    options.Choose(Id::RenderResolution, "1440p");
    options.Choose(Id::TrueUltrawide, "1");
    options.Choose(Id::VoiceLanguage, "japanese");
    std::string text = ReadAll(file);
    Check(Contains(text, "aspect_ratio = 21:9\n") && Contains(text, "window_width = 2520\n") &&
              Contains(text, "render_resolution = 1440p\n") && Contains(text, "true_ultrawide = 1\n") &&
              Contains(text, "voice_language = japanese\n") && !Contains(text, "dcp_japanese_npc_voices") &&
              Contains(text, "# keep\n") &&
              Contains(text, "window_height = 1080\n") && Contains(text, "future_setting = 1\n"),
          "the choices are saved under the launcher's keys with the window width that follows the shape");
    DcpSettings::Values restarted;
    Check(DcpSettings::Read(file.string(), restarted) && restarted.aspect_ratio == "21:9" &&
              restarted.render_resolution == "1440p" && restarted.true_ultrawide &&
              restarted.voice_language == DCP_VOICE_JAPANESE &&
              restarted.requested_width == 2520,
          "a restart reads what the menu saved");
    Check(live.render_resolution == "native" && !live.true_ultrawide && live.voice_language == -1,
          "the running session keeps its values");

    options.Choose(Id::AspectRatio, "16:9");
    text = ReadAll(file);
    Check(!options.Pending(Id::AspectRatio) && Contains(text, "aspect_ratio = 16:9\n") && Contains(text, "window_width = 1920\n"),
          "going back to the running shape clears the wait and restores the width");

    // Automatic is a saved choice of its own: the window width follows the display it resolves on, a restart reads it
    // back as Automatic, and True Aspect Ratio starts On until the user chooses.
    for (const Screen& screen : screens) {
        live.display_width = screen.width;
        live.display_height = screen.height;
        options.Choose(Id::AspectRatio, "auto");
        text = ReadAll(file);
        DcpSettings::Values automatic;
        Check(options.Shown(Id::AspectRatio) == "auto" && Contains(text, "aspect_ratio = auto\n") &&
                  Contains(text, "window_width = " + std::to_string(screen.window_width) + "\n") &&
                  DcpSettings::Read(file.string(), automatic) && automatic.aspect_ratio == "auto",
              "Automatic saves as auto with the width of the shape it resolves to");
        options.Choose(Id::AspectRatio, "16:9");
    }
    live.display_width = live.display_height = 0;
    options.Choose(Id::AspectRatio, "auto");
    DcpSettings::Values automatic_defaults;
    Check(DcpSettings::Read(file.string(), automatic_defaults) && automatic_defaults.true_aspect_ratio,
          "True Aspect Ratio is On under Automatic until it is chosen");
    WriteFile(folder / "automatic_off.ini", "aspect_ratio = auto\ntrue_aspect_ratio = 0\n");
    DcpSettings::Values automatic_off;
    Check(DcpSettings::Read((folder / "automatic_off.ini").string(), automatic_off) && !automatic_off.true_aspect_ratio &&
              automatic_off.aspect_ratio == "auto",
          "turning it Off under Automatic is kept");
    WriteFile(folder / "automatic_wide.ini", "aspect_ratio = auto\ntrue_ultrawide = 1\n");
    DcpSettings::Values automatic_wide;
    Check(DcpSettings::Read((folder / "automatic_wide.ini").string(), automatic_wide) && automatic_wide.true_ultrawide,
          "True Ultrawide keeps its saved value under Automatic");
    Check(Current(automatic_off, Id::AspectRatio) == "auto" && Current(DcpSettings::Values{}, Id::AspectRatio) == "16:9",
          "the menu shows Automatic when it is saved and 16:9 Original by default");
    options.Choose(Id::AspectRatio, "16:9");
    // Controller navigation: the last shape steps on to Automatic and Automatic steps back to the last shape.
    Check(options.Step(Id::AspectRatio, 1).changed && options.Shown(Id::AspectRatio) == "16:10" &&
              options.Step(Id::AspectRatio, -1).changed && options.Shown(Id::AspectRatio) == "16:9" &&
              options.Step(Id::AspectRatio, -1).changed && options.Shown(Id::AspectRatio) == "auto" &&
              options.Step(Id::AspectRatio, 1).changed && options.Shown(Id::AspectRatio) == "16:9",
          "the controller steps through Automatic and the shapes");
    options.Choose(Id::AspectRatio, "auto");
    Check(options.Cycle(Id::AspectRatio).changed && options.Shown(Id::AspectRatio) == "16:9",
          "cycling leaves Automatic for the first shape");
    options.Choose(Id::AspectRatio, "5:4");
    Check(options.Cycle(Id::AspectRatio).changed && options.Shown(Id::AspectRatio) == "auto",
          "cycling past the last shape returns to Automatic");
    options.Choose(Id::AspectRatio, "16:9");

    options.Choose(Id::AspectRatio, "4:3");
    Check(options.Choose(Id::TrueAspectRatio, "1").saved && options.Pending(Id::TrueAspectRatio) && !live.true_aspect_ratio,
          "True Aspect Ratio waits for the restart");
    text = ReadAll(file);
    DcpSettings::Values narrow;
    Check(Contains(text, "aspect_ratio = 4:3\n") && Contains(text, "window_width = 1440\n") &&
              Contains(text, "true_aspect_ratio = 1\n") && Contains(text, "true_ultrawide = 1\n") &&
              DcpSettings::Read(file.string(), narrow) && narrow.true_aspect_ratio && narrow.true_ultrawide &&
              narrow.aspect_ratio == "4:3",
          "it is saved beside True Ultrawide, which keeps its own value");
    const fs::path before = folder / "before_true_aspect.ini";
    WriteFile(before, "aspect_ratio = 4:3\ntrue_ultrawide = 1\n");
    DcpSettings::Values older;
    Check(DcpSettings::Read(before.string(), older) && !older.true_aspect_ratio && older.true_ultrawide,
          "settings saved before it existed keep their picture");

    DcpSettings::Values untouched;
    for (const Id id : {Id::AspectRatio, Id::RenderResolution, Id::TrueUltrawide, Id::TrueAspectRatio, Id::VoiceLanguage}) {
        ApplyLive(untouched, id, id == Id::AspectRatio ? "21:9" : id == Id::RenderResolution ? "4K" : id == Id::VoiceLanguage ? "english" : "1");
    }
    Check(untouched.aspect_ratio == "16:9" && untouched.render_resolution == "native" && !untouched.true_ultrawide &&
              !untouched.true_aspect_ratio && untouched.voice_language == -1,
          "nothing applies them live");

    // The replaced Japanese NPC Voices: while voice_language is absent, its On shows as Japanese and its Off as Game
    // Default; a saved voice_language wins over it.
    const fs::path legacy = folder / "legacy_voices.ini";
    const std::pair<const char*, const char*> migrations[] = {
        {"dcp_japanese_npc_voices = 1\n", "japanese"},
        {"dcp_japanese_npc_voices = on\n", "japanese"},
        {"dcp_japanese_npc_voices = 0\n", "default"},
        {"", "default"},
        {"dcp_japanese_npc_voices = 1\nvoice_language = english\n", "english"},
        {"voice_language = default\ndcp_japanese_npc_voices = 1\n", "default"},
        {"voice_language = klingon\ndcp_japanese_npc_voices = 1\n", "japanese"},
    };
    for (const auto& [ini, shown] : migrations) {
        WriteFile(legacy, ini);
        DcpSettings::Values read;
        Check(DcpSettings::Read(legacy.string(), read) && Current(read, Id::VoiceLanguage) == shown,
              "the legacy voice setting resolves as the launcher resolves it");
    }
    Check(ChoiceIndex(SettingOf(Id::VoiceLanguage), "default") == 0 && ChoiceIndex(SettingOf(Id::VoiceLanguage), "english") == 1 &&
              ChoiceIndex(SettingOf(Id::VoiceLanguage), "japanese") == 2 && ChoiceIndex(SettingOf(Id::VoiceLanguage), "1") < 0 &&
              std::string_view(SettingOf(Id::VoiceLanguage).label) == "Voice Language" &&
              std::string_view(SettingOf(Id::VoiceLanguage).key) == "voice_language",
          "Voice Language offers Game Default, English and Japanese under voice_language");
}

void TestBuildFeatureRows() {
    using namespace DcpOptions;
    DcpSettings::Values none;
    none.features = 0;
    DcpSettings::Values all;
    const Id gated[] = {Id::AspectRatio,   Id::RenderResolution, Id::TrueUltrawide, Id::TrueAspectRatio, Id::VoiceLanguage, Id::UnlockGallery,
                        Id::EnableBossBattle, Id::CameraMode,     Id::CameraZoom,    Id::AiCompanionCooking,
                        Id::StopCookingTimer};
    for (const Setting& setting : kSettings) {
        const bool is_gated = std::find(std::begin(gated), std::end(gated), setting.id) != std::end(gated);
        Check(Available(setting, all), "a build with every feature offers every row");
        Check(Available(setting, none) == !is_gated, "a build with no feature offers only the rows every build has");
    }
    DcpSettings::Values resolution_only;
    resolution_only.features = DcpSettings::RenderResolution;
    Check(Available(SettingOf(Id::RenderResolution), resolution_only) && Available(SettingOf(Id::AspectRatio), resolution_only) &&
              !Available(SettingOf(Id::TrueUltrawide), resolution_only) &&
              !Available(SettingOf(Id::TrueAspectRatio), resolution_only) &&
              !Available(SettingOf(Id::VoiceLanguage), resolution_only),
          "each feature opens its own rows");

    const std::string loader = Source("src/loader.c");
    for (const char* feature : {"DCP_GPU_FEATURE_RENDER_RESOLUTION", "DCP_GPU_FEATURE_TRUE_ULTRAWIDE",
                                "DCP_GPU_FEATURE_VOICE_LANGUAGE", "DCP_GPU_FEATURE_UNLOCK_GALLERY",
                                "DCP_GPU_FEATURE_BOSS_BATTLE", "DCP_GPU_FEATURE_ADVANCED_CAMERA",
                                "DCP_GPU_FEATURE_AI_COMPANION_COOKING", "DCP_GPU_FEATURE_STOP_COOKING_TIMER"}) {
        Check(Contains(loader, feature) && Contains(Source("src/dcpgpu.h"), feature), "the loader reports every feature");
    }
    Check(Contains(loader, "dcp_voice_language_resources(app0,DCP_VOICE_ENGLISH) || dcp_voice_language_resources(app0,DCP_VOICE_JAPANESE)"),
          "the voices row follows the launcher's rule for offering them");
    Check(Contains(Source("gpu/shim/dcpgpu.cpp"), "DcpSettings::Get().features = config->features;"),
          "the video core keeps what the loader reported");
    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    size_t offered = 0;
    for (size_t at = menu.find("&& Offered(setting)"); at != std::string::npos; at = menu.find("&& Offered(setting)", at + 1)) {
        ++offered;
    }
    Check(offered == 2, "both row lists leave out what the build does not support");
}

void TestEveryChoiceRoundTrips(const fs::path& folder) {
    using namespace DcpOptions;
    const fs::path file = folder / "round_trip.ini";
    WriteFile(file,
              "display_mode = windowed\nvsync = 1\npresentation = letterbox\nfsr1 = 0\nrcas = 1\nrcas_strength = 75\n"
              "smaa = 0\nanisotropy = 0\nframe_rate = 60\nshow_fps_title = 0\nshow_resolution_title = 0\nshow_fps = 0\n");
    DcpSettings::Load(file.string());
    Options options(DcpSettings::Get());
    for (const Setting& setting : kSettings) {
        for (const Choice& choice : setting.choices) {
            options.Choose(setting.id, choice.value);
            DcpSettings::Values read;
            DcpSettings::Read(file.string(), read);
            const std::string saved = Current(read, setting.id);
            if (saved != choice.value) {
                std::printf("%s: chose %s, read back %s\n", setting.key, std::string(choice.value).c_str(),
                            saved.c_str());
            }
            Check(saved == choice.value, "a saved choice reads back as the same choice");
            Check(ChoiceIndex(setting, saved) >= 0, "a saved value is one of the choices");
        }
    }
}

void TestStepAndCycle(const fs::path& folder) {
    using namespace DcpOptions;
    const fs::path file = folder / "step.ini";
    WriteFile(file, "frame_rate = 60\nrcas_strength = 75\nsmaa = 0\n");
    DcpSettings::Load(file.string());
    Options options(DcpSettings::Get());

    Check(options.Cycle(Id::AntiAliasing).changed && options.Shown(Id::AntiAliasing) == "1", "cycling flips a toggle on");
    Check(options.Cycle(Id::AntiAliasing).changed && options.Shown(Id::AntiAliasing) == "0", "and back off");
    Check(options.Step(Id::SharpeningStrength, 1).changed && options.Shown(Id::SharpeningStrength) == "80",
          "a step moves to the next value");
    Check(options.Step(Id::SharpeningStrength, -1).changed && options.Shown(Id::SharpeningStrength) == "75",
          "and back");
    options.Choose(Id::SharpeningStrength, "100");
    Check(!options.Step(Id::SharpeningStrength, 1).changed && options.Shown(Id::SharpeningStrength) == "100",
          "a step stops at the last value");
    options.Choose(Id::FrameRate, "0");
    Check(options.Cycle(Id::FrameRate).changed && options.Shown(Id::FrameRate) == "30", "cycling wraps to the first value");
    Check(options.Pending(Id::FrameRate) == true, "stepping a restart setting keeps it pending");

    DcpSettings::Get().rcas_strength = 77;
    Check(options.Step(Id::SharpeningStrength, 1).changed && options.Shown(Id::SharpeningStrength) == "0",
          "a value that is not a choice steps to the first choice");
}

void TestOnlinePlayLocksCheats() {
    using namespace dcp::cheats;
    Check(RowsUsable(true, false), "the cheat rows act with hooks and no Online Play");
    Check(!RowsUsable(true, true), "Online Play locks the rows");
    Check(!RowsUsable(false, false), "a build without hooks has no rows");

    runtime_cheats_set_online(1);
    runtime_cheats_set_available(1);
    Check(runtime_cheats_online_locked() == 1, "Online Play is on");
    Check(!RowsUsable(runtime_cheats_available() != 0, runtime_cheats_online_locked() != 0),
          "the Options page sees the rows locked");
    for (const MenuRow& row : kMenuRows) {
        if (row.kind == RowKind::Toggle) {
            runtime_cheat_toggle(int(row.cheat));
            Check(runtime_cheat_enabled(int(row.cheat)) == 0, "a toggle cannot turn a cheat on during Online Play");
        } else if (row.kind == RowKind::Action) {
            runtime_cheat_action(int(row.action));
            Check(runtime_cheat_action_pending(int(row.action)) == 0, "an action cannot be filed during Online Play");
        }
    }
    Check(runtime_cheat_movement_cycle() == kMovementSpeedOff && runtime_cheat_movement_speed() == kMovementSpeedOff,
          "Movement Speed stays Off during Online Play");
    Check(runtime_cheat_experience_cycle() == kExperienceMultiplierOff &&
              runtime_cheat_experience_multiplier() == kExperienceMultiplierOff,
          "Experience Multiplier stays Off during Online Play");

    runtime_cheats_set_online(0);
    runtime_cheats_start(0, kExperienceMultiplierOff, kMovementSpeedOff);
    Check(RowsUsable(true, runtime_cheats_online_locked() != 0), "the rows act again once Online Play is off");

    Check(StepActivates(RowKind::Toggle, 1, false) && !StepActivates(RowKind::Toggle, 1, true),
          "right turns a cheat on and leaves an On cheat alone");
    Check(StepActivates(RowKind::Toggle, -1, true) && !StepActivates(RowKind::Toggle, -1, false),
          "left turns a cheat off and leaves an Off cheat alone");
    Check(!StepActivates(RowKind::Toggle, 0, true), "no direction does nothing to a toggle");
    Check(StepActivates(RowKind::MovementSpeed, 1, false) && !StepActivates(RowKind::MovementSpeed, -1, false) &&
              StepActivates(RowKind::Experience, 1, false) && !StepActivates(RowKind::Experience, -1, false),
          "a multiplier moves on the right only");
    Check(!StepActivates(RowKind::Action, 1, false) && !StepActivates(RowKind::Action, -1, false),
          "an action runs on a press alone");
}

void TestSharedCheatState() {
    const std::string overlay = Source("gpu/shim/dcp_overlay.cpp");
    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp") + Source("gpu/shim/dcp_options_menu.h") +
                             Source("gpu/shim/dcp_options_ui.h");
    Check(!Contains(menu, "runtime_cheat") && !Contains(menu, "SessionCheats"),
          "the Options menu holds no cheat state of its own");
    Check(Contains(overlay, "void ActivateCheatRow(const dcp::cheats::MenuRow& row)"),
          "one function runs a cheat row");
    Check(Contains(overlay, "ActivateCheatRow(dcp::cheats::kMenuRows[size_t(cheat_list.selected)]);") &&
              Contains(overlay, "ActivateCheatRow(dcp::cheats::kMenuRows[size_t(clicked)]);"),
          "the F10 menu runs its rows through it");
    Check(Contains(overlay, "ActivateCheatRow(row);\n    }\n}\n\nconst char* OptionsCheatNote"),
          "the Options menu runs its rows through it");
    Check(Contains(overlay, "CheatRowText CheatRowState(const dcp::cheats::MenuRow& row)"),
          "one function states a cheat row");
    Check(!Contains(Source("gpu/shim/dcp_settings.cpp"), "cheat"), "the settings file code knows no cheat");
    Check(!Contains(overlay, "\"Locked\""), "no cheat row says Locked");
    Check(Contains(overlay, "dcp::cheats::UnusableRowState(runtime_cheats_online_locked() != 0)"),
          "both menus take an unusable row's status from one function");
    Check(Contains(overlay, "bool OptionsOnlinePlay() {\n    return runtime_online_play_enabled() != 0;"),
          "the Options pages follow the shared Online Play state");
    Check(std::string(dcp::cheats::kOnlineLockoutText) == "Cheats are disabled while Online Play is enabled",
          "the F10 Online Play notice is unchanged");
}

void TestInputWiring() {
    Check(DcpOptions::kKey == SDL_SCANCODE_F1, "F1 opens the Options menu");
    const std::string overlay = Source("gpu/shim/dcp_overlay.cpp");
    Check(Contains(overlay, "if (event.key.scancode == DcpOptions::kKey) {"), "the window thread watches F1");
    Check(Contains(overlay, "DcpOptionsUi::TrackChord(event.gbutton.which, event.gbutton.button, down)"),
          "the window thread watches the controller chord");
    Check(Contains(overlay, "case SDL_EVENT_GAMEPAD_REMOVED:\n        DcpOptionsUi::ForgetPad("),
          "an unplugged controller drops its chord state");

    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    Check(Contains(menu, "ImGuiKey_GamepadFaceRight") && Contains(menu, "ImGuiKey_GamepadL1") &&
              Contains(menu, "ImGuiKey_GamepadR1") && Contains(menu, "ImGuiKey_GamepadFaceDown") &&
              Contains(menu, "ImGuiKey_GamepadDpadUp") && Contains(menu, "ImGuiKey_GamepadLStickUp"),
          "the controller moves, changes, pages and closes");
    Check(Contains(menu, "ImGuiKey_Q") && Contains(menu, "ImGuiKey_E") && Contains(menu, "ImGuiKey_Tab") &&
              Contains(menu, "ImGuiKey_Enter"),
          "the keyboard pages and changes");
    Check(Contains(menu, "ImGuiWindowFlags_NoNav"), "the menu moves through its rows itself");
    Check(!Contains(menu, "kPages"), "the menu pages only through the visible page list");

    const std::string pad = Source("src/runtime_pad.c");
    Check(Contains(pad, "SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_LEFT_STICK) && "
                        "SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_RIGHT_STICK)"),
          "the game never sees L3 and R3 together");
    Check(Contains(pad, "if (dcpgpu_overlay_captures_input()) return; /* settings menu open: neutral input */"),
          "an open menu still holds the game's pad neutral");
    Check(Contains(pad, "if (dcpgpu_overlay_captures_input()) { s->hold_after_capture=1; return; }"),
          "a button held as the menu closes stays hidden from the game until released");
}

void TestPageModel() {
    using DcpOptions::Page;
    const struct {
        bool online_play;
        std::vector<Page> order;
    } cases[] = {{false, {Page::Display, Page::Graphics, Page::Gameplay, Page::Trophies, Page::Controls, Page::Cheats}},
                 {true, {Page::Display, Page::Graphics, Page::Gameplay, Page::Trophies, Page::Online, Page::Controls}}};
    for (const auto& c : cases) {
        const std::string name = c.online_play ? "Online Play" : "offline";
        const DcpOptions::PageList list = DcpOptions::VisiblePages(c.online_play);
        const int count = int(list.count);
        bool same = list.count == c.order.size();
        for (size_t i = 0; same && i < list.count; ++i) {
            same = list.pages[i] == c.order[i];
        }
        Check(same && count == 6, (name + ": the pages and their order").c_str());
        Check((DcpOptions::PageIndex(list, Page::Cheats) >= 0) == !c.online_play &&
                  (DcpOptions::PageIndex(list, Page::Online) >= 0) == c.online_play,
              (name + ": Cheats and Online are never both on offer").c_str());
        Check(dcp::menu::WrapIndex(0, count, -1) == count - 1 && dcp::menu::WrapIndex(count - 1, count, 1) == 0,
              (name + ": paging wraps at both ends").c_str());
        int index = 0;
        bool visited[7] = {};
        for (int step = 0; step < count; ++step) {
            visited[int(list.pages[size_t(index)])] = true;
            index = dcp::menu::WrapIndex(index, count, 1);
        }
        bool every_page = index == 0;
        for (size_t i = 0; i < list.count; ++i) {
            every_page = every_page && visited[int(list.pages[i])];
        }
        Check(every_page, (name + ": a full lap visits each page once").c_str());
    }

    const DcpOptions::PageList offline = DcpOptions::VisiblePages(false);
    const DcpOptions::PageList online = DcpOptions::VisiblePages(true);
    const auto landed = [](const DcpOptions::PageList& list, Page selected) {
        return list.pages[size_t(DcpOptions::RecoverPage(list, selected))];
    };
    Check(landed(online, Page::Cheats) == Page::Controls, "Cheats selected when Online Play starts moves to Controls");
    Check(landed(offline, Page::Online) == Page::Controls, "Online selected when Online Play ends moves to Controls");
    bool kept = true;
    for (const Page page : {Page::Display, Page::Graphics, Page::Gameplay, Page::Trophies, Page::Controls}) {
        kept = kept && landed(online, page) == page && landed(offline, page) == page;
    }
    Check(kept, "a page that is still on offer stays selected");
    Check(landed(online, Page::Online) == Page::Online && landed(offline, Page::Cheats) == Page::Cheats,
          "the page that belongs to the state is kept");
}

// The text of the function that starts at `signature`, up to the next top-level closing brace.
std::string FunctionBody(const std::string& source, const std::string& signature) {
    const size_t start = source.find(signature);
    const size_t end = source.find("\n}\n", start);
    return start == std::string::npos || end == std::string::npos ? std::string() : source.substr(start, end - start);
}

void TestOnlinePageIsObservational() {
    const std::string matching = Source("src/runtime_matching2.cpp");
    const std::string snapshot = FunctionBody(matching, "PageLink page_link() {");
    Check(!snapshot.empty() && Contains(snapshot, "std::lock_guard<std::mutex> lock(g_mutex);"),
          "the page reads the port's state under its lock");
    for (const char* effect : {"request(", "Issue(", "pending[", "make_unique", "->start", "->stop", "poll(", "reset(",
                               "hello", "presence", "friends_fetch", "g.room =", "PushContextEvent", "g.calls"}) {
        Check(!Contains(snapshot, effect), (std::string("the page snapshot does not ") + effect).c_str());
    }

    const std::string runtime = Source("src/runtime_online.cpp");
    const std::string update = FunctionBody(runtime, "extern \"C\" void runtime_online_page_update(");
    Check(!update.empty() && Contains(update, "online::page_link()"), "the page update takes the snapshot");
    for (const char* effect : {"friends_fetch", "pump(", "LobbyLink", "presence_", "peer_socket", "runtime_online_configure"}) {
        Check(!Contains(update, effect), (std::string("the page update does not ") + effect).c_str());
    }
    for (const char* file : {"gpu/shim/dcp_options_online.h", "gpu/shim/dcp_options_menu.cpp", "src/runtime_online_page.h"}) {
        const std::string text = Source(file);
        for (const char* effect : {"LobbyLink", "friends_fetch", "presence_publish", "online_enabled", "online_name",
                                   "SaveEntries", "hello_body"}) {
            Check(!Contains(text, effect), (std::string(file) + " does not touch " + effect).c_str());
        }
    }

    // The only thread the page starts is the Connection test's, running the launcher's own test.
    Check(runtime.find("std::thread(") != std::string::npos && runtime.find("std::thread(", runtime.find("std::thread(") + 1) == std::string::npos &&
              Contains(runtime, "net::run_connection_test(config, identity, name, game)") && Contains(runtime, ".detach();") &&
              Contains(runtime, "test.running.exchange(true)"),
          "the Connection test is the one network action, on one worker thread, started once at a time");

    for (const DcpOptions::Setting& setting : DcpOptions::kSettings) {
        Check(!std::string(setting.key).starts_with("online"), "the Options menu has no Online setting");
    }
}

RuntimeOnlinePage SamplePage() {
    RuntimeOnlinePage page{};
    page.active = 1;
    page.link = RUNTIME_ONLINE_LINK_UP;
    std::strcpy(page.name, "Alice");
    std::strcpy(page.friend_code, "ABCD-EFGH");
    page.friends_known = 1;
    return page;
}

void TestOnlinePage() {
    using namespace DcpOptions;
    RuntimeOnlinePage page = SamplePage();

    std::vector<OnlineRow> rows = OnlineRowsOf(page);
    Check(rows.size() == 3 && rows[0].label == "Online name" && rows[0].value == "Alice" &&
              rows[1].label == "Your friend code" && rows[1].value == "ABCD-EFGH" && rows[2].label == "Connection test" &&
              rows[2].value == "Run test",
          "the page lists the name, the friend code and the Connection test");
    Check(rows[0].action == OnlineAction::None, "the Online name cannot be changed");
    Check(rows[1].action == OnlineAction::CopyCode && rows[2].action == OnlineAction::RunTest,
          "only the friend code copy and the Connection test act");

    page.test = RUNTIME_ONLINE_TEST_RUNNING;
    rows = OnlineRowsOf(page);
    Check(rows[2].value == "Testing..." && rows[2].action == OnlineAction::None,
          "a running test says so and cannot start twice");

    dcp::net::ConnectionReport report;
    report.ready = true;
    report.verdict = "Ready for online play";
    report.lines.push_back({dcp::net::ConnectionReport::Mark::kOk, "Online service", "Connected \xC2\xB7 41 ms"});
    report.lines.push_back({dcp::net::ConnectionReport::Mark::kProblem, "Direct connections", "May be blocked."});
    page.test = RUNTIME_ONLINE_TEST_DONE;
    dcp::online::FillReport(page, report);
    rows = OnlineRowsOf(page);
    Check(rows[2].value == "Ready for online play" && rows[2].lit && !rows[2].warn && rows[2].action == OnlineAction::RunTest,
          "the verdict of the launcher's report is the row's value");
    Check(Contains(rows[2].help, "OK Online service: Connected \xC2\xB7 41 ms") &&
              Contains(rows[2].help, "!! Direct connections: May be blocked."),
          "the report's lines keep the launcher's marks");
    report.ready = false;
    report.verdict = "Limited: some players may not be able to connect to you";
    dcp::online::FillReport(page, report);
    rows = OnlineRowsOf(page);
    Check(rows[2].warn && !rows[2].lit, "a limited verdict is flagged");

    const dcp::OnlinePlayer players[] = {
        {"1", "Bob", false, false, "", "", 0, ""},
        {"2", "Cy", true, false, "Windows", "0.9.0", dcp::net::kOnlineProtocolVersion, ""},
        {"3", "Di", true, true, "Linux", "0.9.0", dcp::net::kOnlineProtocolVersion, ""},
        {"4", "Ed", true, true, "Windows", "0.1.0", dcp::net::kOnlineProtocolVersion + 7, ""},
    };
    dcp::online::FillFriends(page, std::vector<dcp::OnlinePlayer>(std::begin(players), std::end(players)));
    rows = OnlineRowsOf(page);
    Check(rows.size() == 7, "each friend is a row after the test");
    for (size_t i = 0; i < 4 && rows.size() == 7; ++i) {
        const OnlineRow& row = rows[3 + i];
        const dcp::FriendStatus status = dcp::FriendStatusOf(players[i]);
        Check(row.label == players[i].name, "a friend row shows the friend's name");
        Check(row.value.rfind(dcp::FriendPresence(players[i]), 0) == 0 && status.text.rfind(dcp::FriendPresence(players[i]), 0) == 0,
              "a friend row starts with the launcher's presence label");
        Check(Contains(row.value, "Incompatible") == status.incompatible, "Incompatible is shown as the launcher shows it");
        Check(row.lit == players[i].online && row.action == OnlineAction::None, "a friend row is read only");
    }
    Check(rows[3].value == "Offline" && rows[4].value == "Online" && rows[5].value == "Online, in a room" &&
              rows[6].value == "Online, in a room  \xC2\xB7  Incompatible",
          "the labels are the launcher's Offline, Online, Online in a room and Incompatible");
    Check(rows[4].help == "Windows \xC2\xB7 v0.9.0", "platform and version follow in the help");

    page.friend_count = 0;
    page.friend_total = 0;
    Check(Contains(OnlineNote(page), "No friends yet.") && Contains(OnlineNote(page), "managed in the launcher"),
          "an empty friend list is explained and the launcher stays the place for friends");
    page.link = RUNTIME_ONLINE_LINK_UNREACHABLE;
    std::memset(page.friend_code, 0, sizeof(page.friend_code));
    rows = OnlineRowsOf(page);
    Check(rows[1].value == "Not available right now" && rows[1].action == OnlineAction::None,
          "no friend code to copy while the service is unreachable");
    page.link = RUNTIME_ONLINE_LINK_CONNECTING;
    Check(OnlineRowsOf(page)[1].value == "Connecting...", "a friend code still on its way says so");

    RuntimeOnlinePage inactive{};
    std::strcpy(inactive.name, "Zed");
    rows = OnlineRowsOf(inactive);
    Check(rows.size() == 1 && rows[0].action == OnlineAction::None, "a session without online play offers the name alone");
    Check(Contains(OnlineNote(inactive), "not active"), "and says online play is not active");

    page.link = RUNTIME_ONLINE_LINK_OFF;
    rows = OnlineRowsOf(page);
    Check(rows[1].value == "Not available right now" && rows[1].action == OnlineAction::None &&
              Contains(OnlineNote(page), "has not connected"),
          "a game that has not connected shows no friend code and says so");
    page.link = RUNTIME_ONLINE_LINK_UP;
    page.friends_known = 0;
    Check(Contains(OnlineNote(page), "once the game has loaded it"), "an unloaded friend list is explained");

    const std::string model = Source("gpu/shim/dcp_options_online.h");
    for (const char* write : {"SaveEntries", "friends.add", "friends.remove", "friends.accept", "friends.decline", "online_name"}) {
        Check(!Contains(model, write), (std::string("the Online page model has no write: ") + write).c_str());
    }
}

void CheckCheatsStayOff(const std::string& build) {
    using namespace dcp::cheats;
    for (const MenuRow& row : kMenuRows) {
        if (row.kind == RowKind::Toggle) {
            runtime_cheat_toggle(int(row.cheat));
            Check(runtime_cheat_enabled(int(row.cheat)) == 0, (build + ": a cheat stays Off").c_str());
        } else if (row.kind == RowKind::Action) {
            runtime_cheat_action(int(row.action));
            Check(runtime_cheat_action_pending(int(row.action)) == 0, (build + ": no action is filed").c_str());
        }
    }
    Check(runtime_cheat_movement_cycle() == kMovementSpeedOff && runtime_cheat_movement_speed() == kMovementSpeedOff,
          (build + ": Movement Speed stays Off").c_str());
    Check(runtime_cheat_experience_cycle() == kExperienceMultiplierOff &&
              runtime_cheat_experience_multiplier() == kExperienceMultiplierOff,
          (build + ": Experience Multiplier stays Off").c_str());
}

// The Options menu is host-side: the only per-build fact it meets is whether the build has the native cheat hooks, and
// that is asked of the same runtime functions the F10 menu uses.
void TestEveryBuild() {
    using namespace dcp::cheats;
    const std::span<const dcp::GameBuild> builds = dcp::SupportedBuilds();
    Check(builds.size() == 8, "the Options menu is checked against all 8 supported builds");
    const unsigned every_cheat = (1u << kCheatCount) - 1;
    for (const dcp::GameBuild& build : builds) {
        for (int online = 0; online <= 1; ++online) {
            const std::string name = std::string(build.label) + (online ? ", Online Play" : "");
            runtime_cheats_set_available(0);
            runtime_cheats_set_online(online);
            runtime_cheats_start(every_cheat, 10, 4);

            const int hooks = runtime_cheats_hooks_wanted(build.cheats);
            Check(hooks == (build.cheats && !online), (name + ": the hooks follow the build and Online Play").c_str());
            runtime_cheats_set_available(hooks);
            Check(runtime_cheats_online_locked() == online, (name + ": the lock follows Online Play alone").c_str());
            Check(RowsUsable(runtime_cheats_available() != 0, runtime_cheats_online_locked() != 0) ==
                      (build.cheats && !online),
                  (name + ": the Cheats page acts exactly when F10 would").c_str());
            const DcpOptions::PageList pages = DcpOptions::VisiblePages(runtime_cheats_online_locked() != 0);
            Check(pages.count == 6 && (DcpOptions::PageIndex(pages, DcpOptions::Page::Online) >= 0) == (online != 0) &&
                      (DcpOptions::PageIndex(pages, DcpOptions::Page::Cheats) >= 0) == (online == 0),
                  (name + ": Online replaces Cheats exactly when Online Play is on").c_str());
            const bool locked = runtime_cheats_online_locked() != 0;
            const char* status = UnusableRowState(locked);
            if (online) {
                Check(status == nullptr, (name + ": Online Play shows no per-row status").c_str());
            } else if (!build.cheats) {
                Check(status && std::string(status) == "Unavailable", (name + ": no hooks still reads Unavailable").c_str());
            }
            const int expected = online ? RUNTIME_CHEATS_ONLINE_LOCKED
                                 : build.cheats ? RUNTIME_CHEATS_LISTED
                                                : RUNTIME_CHEATS_UNAVAILABLE;
            Check(runtime_cheats_log_state(build.cheats) == expected, (name + ": the log states the same support").c_str());
            if (online) {
                for (const CheatInfo& info : kCheats) {
                    Check(runtime_cheat_enabled(int(info.cheat)) == 0, (name + ": no saved cheat survives").c_str());
                }
                CheckCheatsStayOff(name);
            }
        }
    }
    runtime_cheats_set_online(0);
    runtime_cheats_set_available(0);
    runtime_cheats_start(0, kExperienceMultiplierOff, kMovementSpeedOff);
}

// No file of the Options menu's path names a build, so none can leave a supported build out.
void TestEveryRowIsTranslated() {
    std::vector<std::string> english;
    for (const dcp::localization::UiTextRow& row : dcp::localization::PortugueseBrazilUiText().rows) {
        english.push_back(row.english);
    }
    const auto translated = [&](const char* text) { return std::find(english.begin(), english.end(), text) != english.end(); };
    for (const DcpOptions::Setting& setting : DcpOptions::kSettings) {
        Check(translated(setting.label) && translated(setting.help), "every Options row has Portuguese (Brazil) text");
    }
    for (const DcpOptions::Page page : {DcpOptions::Page::Display, DcpOptions::Page::Graphics, DcpOptions::Page::Gameplay,
                                        DcpOptions::Page::Trophies,
                                        DcpOptions::Page::Online, DcpOptions::Page::Controls}) {
        Check(translated(DcpOptions::PageName(page)) && translated(DcpOptions::PageNote(page)),
              "every Options page has Portuguese (Brazil) text");
    }
}

void TestConnectionLinesAreTranslated() {
    const std::string lines = "\nOK Online service: Connected \xC2\xB7 32 ms"
                              "\n!! Direct connections: May be blocked by your network or firewall on UDP port 3658.";
    Check(DcpOptions::TranslateTestLines(lines) == lines, "English keeps the Connection test lines");
    dcp::localization::SetActiveLanguage(dcp::kPortugueseBrazilKey);
    Check(DcpOptions::TranslateTestLines(lines) ==
              "\nOK Serviço online: Conectado \xC2\xB7 32 ms"
              "\n!! Conexões diretas: Pode estar bloqueado pela sua rede ou firewall na porta UDP 3658.",
          "the Connection test lines keep their marks and values in Portuguese (Brazil)");
    dcp::localization::SetActiveLanguage("english");
}

void TestExitGameHotkeyInfo(const fs::path& folder) {
    const std::string chord = "L1 + R1 + Options";
    DcpSettings::Values defaults;
    Check(defaults.exit_key == SDL_SCANCODE_F9 && defaults.controller_exit_shortcut,
          "Exit Game is F9 with the controller shortcut on by default");
    using DcpControllerLabels::Family;
    Check(DcpOptions::ExitGameHotkeyText("F9", defaults.controller_exit_shortcut, Family::kPlayStation) == "F9  /  " + chord,
          "F1 lists the key and the controller chord while the shortcut is on");
    Check(DcpOptions::ExitGameHotkeyText("F9", defaults.controller_exit_shortcut, Family::kXbox) == "F9  /  LB + RB + Menu",
          "the Exit Game chord uses Xbox names with Xbox prompts");
    Check(DcpOptions::ExitGameHotkeyText("", true, Family::kPlayStation) == chord,
          "without a keyboard the line is only the controller chord");
    Check(DcpOptions::ExitGameHotkeyText("F9", false, Family::kXbox) == "F9" &&
              !Contains(DcpOptions::ExitGameHotkeyText("F9", false, Family::kXbox), "LB"),
          "F1 lists only the key while the controller shortcut is Off");

    const fs::path file = folder / "exit_game.ini";
    WriteFile(file, "hotkey_exit_game = pause\ncontroller_exit_shortcut = 0\n");
    DcpSettings::Values saved;
    Check(DcpSettings::Read(file.string(), saved) && saved.exit_key == SDL_SCANCODE_PAUSE && !saved.controller_exit_shortcut,
          "a saved key and an Off shortcut are read");
    Check(DcpOptions::ExitGameHotkeyText("Pause", saved.controller_exit_shortcut, Family::kPlayStation) == "Pause",
          "a rebound key is shown instead of F9");
    WriteFile(file, "hotkey_exit_game = notakey\ncontroller_exit_shortcut = banana\n");
    DcpSettings::Values bad;
    Check(DcpSettings::Read(file.string(), bad) && bad.exit_key == SDL_SCANCODE_F9 && bad.controller_exit_shortcut,
          "an invalid key and an invalid flag keep the defaults");
    WriteFile(file, "hotkey_exit_game = escape\n");
    DcpSettings::Values escape;
    Check(DcpSettings::Read(file.string(), escape) && escape.exit_key == SDL_SCANCODE_F9, "Escape is never bound");
    WriteFile(file, "controller_exit_shortcut = 1\nhotkey_cheats_menu = f8\n");
    DcpSettings::Values other;
    Check(DcpSettings::Read(file.string(), other) && other.exit_key == SDL_SCANCODE_F9 && other.menu_key == SDL_SCANCODE_F8,
          "another hotkey never moves Exit Game");

    constexpr uint32_t kL1 = 1u << 9, kR1 = 1u << 10, kStart = 1u << 6; // SDL_GamepadButton values
    dcp::menu::Chord options_chord(kL3 | kR3);
    Check(!options_chord.Poll(kL1 | kR1 | kStart) && !options_chord.Poll(kL1 | kR1 | kStart | kL3) &&
              options_chord.Poll(kL1 | kR1 | kStart | kL3 | kR3),
          "the exit chord never opens the Options menu, and L3 + R3 still does with it held");

    const std::string menu = Source("gpu/shim/dcp_options_menu.cpp");
    Check(Contains(menu, "or_off(DcpOptions::ExitGameHotkeyText(KeyText(settings.exit_key), settings.controller_exit_shortcut, family))"),
          "the Hotkeys list shows Exit Game from the saved key and the setting");
    Check(Contains(menu, "{dcp::Tr(\"Options menu\"), DcpOptions::OptionsMenuHotkeyText(KeyText(DcpOptions::kKey), family)}"),
          "the Options menu chord line comes from the prompt family");
    Check(DcpOptions::OptionsMenuHotkeyText("F1", Family::kPlayStation) == "F1  /  L3 + R3" &&
              DcpOptions::OptionsMenuHotkeyText("F1", Family::kXbox) == "F1  /  LS + RS",
          "the Options menu chord is named in both families");
    Check(Contains(menu, "constexpr uint32_t kChordButtons = (1u << SDL_GAMEPAD_BUTTON_LEFT_STICK) | (1u << SDL_GAMEPAD_BUTTON_RIGHT_STICK);"),
          "the Options menu chord is still L3 + R3");
    // The chord is fixed text: no setting row lets F1 edit it, and F1 has no row for the controller shortcut.
    for (const DcpOptions::Setting& setting : DcpOptions::kSettings) {
        Check(std::string(setting.key) != "controller_exit_shortcut" && std::string(setting.key) != "hotkey_exit_game",
              "F1 does not edit the Exit Game shortcuts");
    }

    // DCP-TWGQWK: Comms Wheel controller shortcut defaults to View / Back + D-pad Up, not bare D-pad Up.
    Check(defaults.comms_wheel_chord == dcp::comms::kDefaultControllerShortcut,
          "DCP-TWGQWK Comms Wheel controller shortcut defaults to safe chord");
    Check(DcpOptions::CommsWheelHotkeyText("T", defaults.comms_wheel_chord, Family::kXbox) == "T  /  View + D-pad Up",
          "DCP-TWGQWK F1 shows keyboard key and default controller chord");
    Check(DcpOptions::CommsWheelHotkeyText("T", defaults.comms_wheel_chord, Family::kPlayStation) == "T  /  Share + D-pad Up",
          "the desktop names a DualShock's Back button Share");
    Check(DcpOptions::CommsWheelHotkeyText("T", 1, Family::kXbox) == "T  /  LB + D-pad Up",
          "a shoulder Comms Wheel chord uses the family's shoulder name");
    Check(DcpOptions::CommsWheelHotkeyText("T", dcp::comms::kControllerShortcutOff, Family::kXbox) == "T",
          "DCP-TWGQWK F1 shows only keyboard key when controller shortcut is Off");
    WriteFile(file, "hotkey_comms_wheel = g\ncontroller_comms_wheel = off\n");
    DcpSettings::Values comms_saved;
    Check(DcpSettings::Read(file.string(), comms_saved) && comms_saved.comms_key == SDL_SCANCODE_G &&
              comms_saved.comms_wheel_chord == dcp::comms::kControllerShortcutOff,
          "DCP-TWGQWK saved Comms Wheel controller shortcut is read");
    WriteFile(file, "hotkey_comms_wheel = t\n");
    DcpSettings::Values comms_upgrade;
    Check(DcpSettings::Read(file.string(), comms_upgrade) &&
              comms_upgrade.comms_wheel_chord == dcp::comms::kDefaultControllerShortcut,
          "DCP-TWGQWK old config without controller_comms_wheel gets safe default");
    WriteFile(file, "controller_comms_wheel = invalid_chord\n");
    DcpSettings::Values comms_bad;
    Check(DcpSettings::Read(file.string(), comms_bad) &&
              comms_bad.comms_wheel_chord == dcp::comms::kDefaultControllerShortcut,
          "DCP-TWGQWK invalid controller_comms_wheel falls back to safe default");
    Check(Contains(menu, "or_off(DcpOptions::CommsWheelHotkeyText(KeyText(settings.comms_key), settings.comms_wheel_chord, family))"),
          "DCP-TWGQWK Options menu shows Comms Wheel key and controller shortcut");

    Check(DcpControllerLabels::Resolve(true) == Family::kXbox && DcpControllerLabels::Resolve(false) == Family::kPlayStation,
          "button names follow the Controller prompts setting, on-screen controller included");
    Check(DcpControllerLabels::Shortcut(Family::kXbox, "L1 + R1 + Options") == "LB + RB + Menu" &&
              DcpControllerLabels::Shortcut(Family::kXbox, "Cross") == "A" &&
              DcpControllerLabels::Shortcut(Family::kXbox, "D-pad Up") == "D-pad Up",
          "a shortcut label renames only the buttons it knows");
    const std::string ps_footer = DcpOptions::FooterHints(Family::kPlayStation, true);
    const std::string xbox_footer = DcpOptions::FooterHints(Family::kXbox, true);
    const std::string touch_footer = DcpOptions::FooterHints(Family::kPlayStation, false);
    Check(Contains(ps_footer, "Cross  Change") && Contains(ps_footer, "[L1] [R1] / Q E") && Contains(ps_footer, "Circle / Esc") &&
              !Contains(ps_footer, "LB"),
          "the PlayStation footer names Cross, L1/R1 and Circle with the keys after them");
    Check(Contains(xbox_footer, "A  Change") && Contains(xbox_footer, "[LB] [RB] / Q E") && Contains(xbox_footer, "B / Esc"),
          "the Xbox footer names A, LB/RB and B");
    Check(Contains(touch_footer, "D-pad  Select") && !Contains(touch_footer, "Esc") && !Contains(touch_footer, "Q E") &&
              !Contains(touch_footer, "Arrows"),
          "without a keyboard the footer names no keys");
    Check(DcpOptions::ConfirmCancelHint("Controller: %s = OK, %s = cancel", Family::kXbox) == "Controller: A = OK, B = cancel" &&
              DcpOptions::ConfirmCancelHint("Controller: %s = OK, %s = cancel", Family::kPlayStation) ==
                  "Controller: Cross = OK, Circle = cancel",
          "dialog hints name the confirm and cancel buttons of the family");
    Check(DcpOptions::ConfirmHint("Press %s to run it.", Family::kXbox, true) == "Press A or Enter to run it." &&
              DcpOptions::ConfirmHint("Press %s to run it.", Family::kPlayStation, false) == "Press Cross to run it.",
          "online actions name the confirm button, and Enter only with a keyboard");
    const std::string overlay = Source("gpu/shim/dcp_overlay.cpp");
    Check(!Contains(overlay, "Cross (A)") && !Contains(overlay, "Circle (B)"),
          "the overlay dialogs no longer mix both families' names");
    Check(!Contains(menu, "[LB] [RB]") && !Contains(menu, " / A  "),
          "the Options tabs and footer have no fixed Xbox names");
    dcp::localization::SetActiveLanguage(dcp::kPortugueseBrazilKey);
    Check(DcpOptions::FooterHints(Family::kPlayStation, false).find("Direcional  Selecionar") == 0 &&
              Contains(DcpOptions::FooterHints(Family::kPlayStation, false), "Cruz  Alterar"),
          "the touch footer is translated, button names included");
    Check(DcpOptions::ConfirmCancelHint("D-pad: choose   %s: OK   %s: cancel", Family::kPlayStation) ==
              "Direcional: escolher   Cruz: OK   Círculo: cancelar",
          "the dialog hint is translated around the button names");
    Check(DcpOptions::ConfirmHint("Press %s to copy it.", Family::kPlayStation, true) == "Pressione Cruz ou Enter para copiar.",
          "the online action hint is translated");
    dcp::localization::SetActiveLanguage("english");
    const std::string portuguese = Source("launcher/localization/pt_br_ui_text.cpp");
    Check(Contains(portuguese, "Exit Game\tSair do jogo\n"), "the Exit Game label is translated");
}

void TestNoBuildIdentity() {
    const char* const files[] = {"gpu/shim/dcp_options_menu.h", "gpu/shim/dcp_options_menu.cpp",
                                 "gpu/shim/dcp_options_ui.h",   "gpu/shim/dcp_options_online.h",
                                 "src/runtime_online_page.h",   "src/runtime_online_overlay.h",
                                 "gpu/shim/dcp_overlay.cpp",
                                 "gpu/shim/dcp_settings.h",     "gpu/shim/dcp_settings.cpp",
                                 "src/dcp_menu_input.h",        "src/dcp_cheat_menu.h",
                                 "src/runtime_pad.c",           "src/runtime_cheats.h",
                                 "src/runtime_cheats.cpp"};
    const char* const tokens[] = {"CUSA", "GameBuild", "game_build", "SupportedBuilds", "DCP_GAME_BUILD", "eboot"};
    for (const char* file : files) {
        const std::string text = Source(file);
        Check(!text.empty(), (std::string(file) + " is read").c_str());
        for (const char* token : tokens) {
            Check(!Contains(text, token), (std::string(file) + " does not name a build: " + token).c_str());
        }
    }
}

} // namespace

int main() {
    const PrivateTemp temp("dcp-options-menu-tests");
    TestChord();
    TestToggleAndMutualExclusion();
    TestCloseGate();
    TestStepping();
    TestSettingsTable();
    TestEveryRowIsTranslated();
    TestConnectionLinesAreTranslated();
    const fs::path folder = MakeTemporaryFolder();
    TestPersistence(folder);
    TestSkipOffers(folder);
    TestSkipIntro(folder);
    TestUnlockGallery(folder);
    TestJapaneseMenuButtons(folder);
    TestTrophyNotifications(folder);
    TestControllerRumble(folder);
    TestNintendoControls(folder);
    TestExitGameHotkeyInfo(folder);
    TestMouseControls(folder);
    TestEnableBossBattle(folder);
    TestAiCompanionCooking(folder);
    TestStopCookingTimer(folder);
    TestEndgameUnlocks(folder);
    TestLauncherParity();
    TestRendererRow(folder);
    TestRenderShapeRows(folder);
    TestBuildFeatureRows();
    TestEveryChoiceRoundTrips(folder);
    TestStepAndCycle(folder);
    TestOnlinePlayLocksCheats();
    TestSharedCheatState();
    TestInputWiring();
    TestPageModel();
    TestOnlinePage();
    TestOnlinePageIsObservational();
    TestEveryBuild();
    TestNoBuildIdentity();
    fs::remove_all(folder);
    if (failures) {
        std::printf("OPTIONS MENU: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("OPTIONS MENU OK: 0 failure(s)\n");
    return 0;
}
