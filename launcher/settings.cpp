#include "settings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <system_error>
#include <utility>
#include <vector>

#include "character_highlight_core.h"
#include "dcp_comms.h"
#ifndef __ANDROID__
#include "dcp_displays.h"
#endif
#include "dcp_keyboard_player.h"
#include "dcp_pad_assign.h"
#include "dcp_keys.h"
#include "dcp_launcher.h"
#include "dcp_resolution.h"
#include "dcp_touchscreen.h"
#include "dcp_voice.h"
#include "../gpu/shim/dcp_renderer.h"
#include "game_files.h"
#include "game_process.h"
#include "net/online_version.h"
#include "online_settings.h"
#include "text_languages.h"
#include "trophies/trophy_notice.h"
#include "utf8.h"

namespace dcp {
namespace {

constexpr ManagedSetting kBaseSettings[] = {
    {kShowLauncherKey, "1"},
    {kDisplayModeKey, "windowed"},
    {kWindowWidthKey, "1920"},
    {kWindowHeightKey, "1080"},
    {kMonitorKey, "1"},
    {kVSyncKey, "1"},
    {kPresentationKey, kDefaultPresentation},
    {kUpscaleKey, "0"},
    {kSharpenKey, "1"},
    {kSharpenStrengthKey, "75"},
    {kRenderResolutionKey, kNativeResolution},
    {kAspectRatioKey, kDefaultAspectRatio},
    {kTrueUltrawideKey, "0"},
    {kTrueAspectRatioKey, "0"},
    {kCameraModeKey, "original"},
    {kCameraZoomKey, "dynamic"},
    {kGraphicsCardKey, ""},
    {kRendererKey, kDefaultRenderer},
    {kAntiAliasingKey, "0"},
    {kAnisotropyKey, "0"},
    {kTextLanguageKey, "english"},
    {kLauncherLanguageKey, "english"},
    {kFrameRateKey, "60"},
    {kShowFpsTitleKey, "0"},
    {kShowResolutionTitleKey, "0"},
    {kShowFrameCounterKey, "0"},
    {kDetailedLoggingKey, "1"},
    {kControllerPromptsKey, "playstation"},
    {kArachnophobiaSafeModeKey, "0"},
    {kVoiceLanguageKey, "default"},
    {kLegacyJapaneseNpcVoicesKey, "0"},
    {kAllowOverlayProgramsKey, "0"},
    {kSkipIntroKey, "0"},
    {kJapaneseMenuButtonsKey, "0"},
    {kControllerRumbleKey, "1"},
    {kNintendoControlsKey, "0"},
    {kKeyboardPlayerKey, "auto"},
    {kControllerAssignmentsKey, ""},
    {kControllerExitShortcutKey, "1"},
    {kMouseControlsKey, "1"},
    {kMouseSensitivityKey, "100"},
    {kMousePointerModeKey, "hold"},
    {kMouseSteamDeckTrackpadKey, "auto"},
    {kTouchscreenModeKey, kTouchscreenModePs4Touchpad},
    {kStorySkipOfferKey, "0"},
    {kTutorialSkipOfferKey, "0"},
    {kUnlockGalleryKey, "0"},
    {kEnableBossBattleKey, "0"},
    {kAiCompanionCookingKey, "0"},
    {kStopCookingTimerKey, "0"},
    {kShareBossBattleStatisticsKey, "0"},
    {kShareDeviceDiagnosticsKey, "0"},
    {kQuadListRouteKey, "default"},
    {kAndroidPerformanceHintsKey, "0"},
    {kControllerCharacterHighlightKey, "back+r3"},
    {kControllerCommsWheelKey, "back+dpad_up"},
    {kUnlockLabyrinthKey, "0"},
    {kUnlockUltimateTowerKey, "0"},
    {kTrophyNotificationsKey, "1"},
    {kTrophyNotificationPositionKey, "top_right"},
    {kTrophyNotificationDurationKey, "5"},
    {kTrophyNotificationSizeKey, "100"},
    {kTrophyNotificationSoundKey, "1"},
    {kTrophyNotificationVolumeKey, "70"},
    {kOnlineEnabledKey, "0"},
    {kOnlineNameKey, net::kDefaultOnlineName},
    {kOnlineUdpPortKey, "0"},
    {kOnlineStunKey, net::kDefaultStunServers},
    {kConnectionTestPortKey, "0"},
    {kLeaderboardsNoticeKey, "0"},
    {kLeaderboardParticipationKey, "1"},
    {kPingDisplayKey, "0"},
    {kLobbyVisibleKey, "0"},
    {kEarlyStoryOnlineKey, "0"},
    {cheats::kInfiniteHealthKey, "0"},
    {cheats::kInfiniteAllyHealthKey, "0"},
    {cheats::kInfiniteManaKey, "0"},
    {cheats::kInfiniteAllyManaKey, "0"},
    {cheats::kInfiniteLivesKey, "0"},
    {cheats::kInfiniteDurabilityKey, "0"},
    {cheats::kInfiniteAllyDurabilityKey, "0"},
    {cheats::kInfiniteArrowsKey, "0"},
    {cheats::kInfiniteSkillPointsKey, "0"},
    {cheats::kInfiniteSkillUsesKey, "0"},
    {cheats::kInfiniteItemsKey, "0"},
    {cheats::kInfiniteAllySkillUsesKey, "0"},
    {cheats::kInfiniteAllyItemsKey, "0"},
    {cheats::kInfiniteGoldKey, "0"},
    {cheats::kMovementSpeedKey, "1"},
    {cheats::kLegacyMovementSpeedKey, "0"},
    {cheats::kExperienceMultiplierKey, "1"},
    {cheats::kDamageTakenKey, "100"},
    {cheats::kDamageMultiplierKey, "1"},
    {kLauncherXKey, ""},
    {kLauncherYKey, ""},
    {kLauncherWidthKey, ""},
    {kLauncherHeightKey, ""},
    {kLauncherMaximizedKey, "0"},
    {kLauncherFullscreenKey, "0"},
};

static_assert(std::string_view(kTrophyNotificationsKey) == trophies::notice::kEnabledKey &&
              std::string_view(kTrophyNotificationPositionKey) == trophies::notice::kPositionKey &&
              std::string_view(kTrophyNotificationDurationKey) == trophies::notice::kDurationKey &&
              std::string_view(kTrophyNotificationSizeKey) == trophies::notice::kSizeKey &&
              std::string_view(kTrophyNotificationSoundKey) == trophies::notice::kSoundKey &&
              std::string_view(kTrophyNotificationVolumeKey) == trophies::notice::kVolumeKey);

constexpr std::string_view kPlacementKeys[] = {kLauncherXKey,         kLauncherYKey,         kLauncherWidthKey,
                                                kLauncherHeightKey,    kLauncherMaximizedKey, kLauncherFullscreenKey};

constexpr char kFileHeader[] =
    "# Dragon's Crown Pro user settings (written by the launcher; F11 saves the display mode).\n"
    "# Remove a line to use the default.\n";

} // namespace

std::span<const ManagedSetting> ManagedSettings() {
    static const std::vector<ManagedSetting> settings = [] {
        static std::deque<std::string> default_names;
        std::vector<ManagedSetting> all(std::begin(kBaseSettings), std::end(kBaseSettings));
        for (const DcpKeyInfo& action : dcp_key_actions) {
            char name[32];
            default_names.emplace_back(dcp_key_name(action.default_scancode, name, sizeof(name)));
            all.push_back({action.ini_key, default_names.back()});
        }
        for (const DcpMouseActionInfo& action : dcp_mouse_actions) {
            all.push_back({action.ini_key, dcp_mouse_button_name(action.default_button)});
        }
        all.push_back({dcp_wheel_up_key, dcp_wheel_target_name(DCP_WHEEL_NONE)});
        all.push_back({dcp_wheel_down_key, dcp_wheel_target_name(DCP_WHEEL_NONE)});
        return all;
    }();
    return settings;
}

bool IsValidSetting(std::string_view key, std::string_view value) {
    const auto one_of = [&](std::initializer_list<std::string_view> values) {
        return std::find(values.begin(), values.end(), value) != values.end();
    };
    if (std::any_of(std::begin(dcp_key_actions), std::end(dcp_key_actions),
                    [&](const DcpKeyInfo& action) { return key == action.ini_key; })) {
        return dcp_key_from_name(std::string(value).c_str()) != 0;
    }
    if (const std::string mouse_key(key); dcp_mouse_setting_key(mouse_key.c_str())) {
        return dcp_mouse_setting_value_valid(mouse_key.c_str(), std::string(value).c_str()) != 0;
    }
    if (key == kKeyboardPlayerKey) {
        return dcp_keyboard_player_from_name(std::string(value).c_str()) >= 0;
    }
    if (key == kControllerAssignmentsKey) {
        // The game's contract (dcp_pad_assign_load): unusable entries are skipped, the usable ones still apply.
        DcpPadRequests parsed;
        dcp_pad_assign_parse(std::string(value).c_str(), &parsed);
        return value.empty() || parsed.count > 0;
    }
    if (key == kControllerCharacterHighlightKey) {
        return highlight::ChordFromName(value) >= 0;
    }
    if (key == kControllerCommsWheelKey) {
        return comms::ControllerShortcutFromName(value) >= 0;
    }
    if (key == kDisplayModeKey) {
        return one_of({"windowed", "borderless"});
    }
    if (key == kAnisotropyKey) {
        return one_of({"0", "2", "4", "8", "16"});
    }
    if (key == kTextLanguageKey) {
        const std::span<const GameBuild> builds = SupportedBuilds();
        return std::any_of(builds.begin(), builds.end(), [&](const GameBuild& build) {
            const std::span<const TextLanguage> languages = TextLanguagesOf(&build);
            return std::any_of(languages.begin(), languages.end(),
                               [&](const TextLanguage& language) { return value == language.key; });
        });
    }
    if (key == kLauncherLanguageKey) {
        return one_of({kEnglishKey, kPortugueseBrazilKey});
    }
    if (key == kTouchscreenModeKey) {
        return one_of({kTouchscreenModePs4Touchpad, kTouchscreenModePsVitaDirectTouch});
    }
    if (key == kCameraModeKey) {
        return advanced_camera_mode_from_key(std::string(value).c_str()) >= 0;
    }
    if (key == kCameraZoomKey) {
        return advanced_camera_zoom_from_key(std::string(value).c_str()) >= 0;
    }
    if (key == kFrameRateKey) {
        return one_of({"30", "60", "90", "120", "144", "165", "240", "0"});
    }
    if (key == kPresentationKey) {
        return std::any_of(std::begin(kPresentationChoices), std::end(kPresentationChoices),
                           [&](const PresentationChoice& choice) { return value == choice.key; });
    }
    if (key == kRendererKey) {
        return std::any_of(std::begin(kRendererChoices), std::end(kRendererChoices),
                           [&](const RendererChoice& choice) { return value == choice.key; });
    }
    if (key == kControllerPromptsKey) {
        return one_of({"playstation", "xbox"});
    }
    if (key == kVoiceLanguageKey) {
        return dcp_voice_language_parse(std::string(value).c_str()) >= 0;
    }
    if (key == cheats::kDamageTakenKey) {
        return std::any_of(std::begin(cheats::kDamageTakenChoices), std::end(cheats::kDamageTakenChoices),
                           [&](const cheats::Choice& choice) { return value == choice.saved; });
    }
    if (key == cheats::kDamageMultiplierKey) {
        return std::any_of(std::begin(cheats::kDamageMultiplierChoices), std::end(cheats::kDamageMultiplierChoices),
                           [&](const cheats::Choice& choice) { return value == choice.saved; });
    }
    if (key == cheats::kExperienceMultiplierKey) {
        return std::any_of(std::begin(cheats::kExperienceChoices), std::end(cheats::kExperienceChoices),
                           [&](const cheats::Choice& choice) { return value == choice.saved; });
    }
    if (key == cheats::kMovementSpeedKey) {
        return std::any_of(std::begin(cheats::kMovementSpeedChoices), std::end(cheats::kMovementSpeedChoices),
                           [&](const cheats::Choice& choice) { return value == choice.saved; });
    }
    if (key == kRenderResolutionKey) {
        return std::any_of(std::begin(dcp_resolutions), std::end(dcp_resolutions),
                           [&](const DcpResolution& resolution) { return value == resolution.key; });
    }
    if (key == kAspectRatioKey) {
        return dcp_aspect_is_auto(std::string(value).c_str()) ||
               std::any_of(std::begin(dcp_aspect_ratios), std::end(dcp_aspect_ratios),
                           [&](const DcpAspectRatio& aspect) { return value == aspect.key; });
    }
    if (IsOnlineSetting(key)) {
        return IsValidOnlineSetting(key, value);
    }
    if (trophies::notice::IsSettingKey(key)) {
        return trophies::notice::IsValidSetting(key, value);
    }
    return true;
}

bool IsLauncherPlacementSetting(std::string_view key) {
    for (const std::string_view placement_key : kPlacementKeys) {
        if (placement_key == key) {
            return true;
        }
    }
    return false;
}

// Removes every active `key = value` line, keeping all other lines as they are.
static bool DropSettingLines(const std::filesystem::path& path, std::string_view key) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::string kept, line;
    bool dropped = false;
    while (std::getline(in, line)) {
        std::string_view text = line;
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        const size_t equals = text.find('=');
        std::string_view name = text.substr(0, equals);
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
            name.remove_suffix(1);
        }
        if (equals != std::string_view::npos && !text.starts_with('#') && name == key) {
            dropped = true;
            continue;
        }
        kept += line;
        kept += '\n';
    }
    in.close();
    if (!dropped) {
        return true;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << kept;
    return bool(out.flush());
}

LauncherSettings::LauncherSettings(std::filesystem::path file) : file_(std::move(file)) {
    true_value = "1";
    false_value = "0";
    const trg::TextFileSettings stored(Utf8(file_));
    for (const ManagedSetting& setting : ManagedSettings()) {
        if (stored.Has(setting.key)) {
            saved_[std::string(setting.key)] = stored.Get(setting.key);
        }
    }
    pending_ = saved_;
    // Renderer and Vulkan Compatibility were two settings: read them as the one Renderer choice.
    legacy_renderer_ = stored.Has(DcpRenderer::LegacyVulkanCompatibilityKey);
    if (legacy_renderer_ || stored.Has(kRendererKey)) {
        migrated_renderer_ = DcpRenderer::ChoiceKeys[DcpRenderer::Migrate(
            stored.Get(kRendererKey), stored.Get(DcpRenderer::LegacyVulkanCompatibilityKey))];
        pending_[kRendererKey] = migrated_renderer_;
    }
    for (const char* legacy_key : kLegacyNintendoControlsKeys) {
        legacy_nintendo_ = legacy_nintendo_ || stored.Has(legacy_key);
        if (!stored.Has(kNintendoControlsKey) && stored.GetBool(legacy_key, false)) {
            pending_[kNintendoControlsKey] = "1";
        }
    }
}

std::string LauncherSettings::Get(std::string_view key, std::string_view def) const {
    const auto it = pending_.find(key);
    if (it == pending_.end() || it->second.empty() || !IsValidSetting(key, it->second)) {
        return std::string(def);
    }
    return it->second;
}

void LauncherSettings::Set(std::string_view key, std::string value) {
    pending_[std::string(key)] = std::move(value);
}

bool LauncherSettings::Save() {
    Values changes;
    for (const auto& [key, value] : pending_) {
        const auto saved = saved_.find(key);
        if (saved == saved_.end() || saved->second != value) {
            changes.emplace(key, value);
        }
    }
    const bool forget_aspect = saved_.contains(kTrueAspectRatioKey) && !pending_.contains(kTrueAspectRatioKey);
    if (changes.empty() && !legacy_renderer_ && !legacy_nintendo_ && !forget_aspect) {
        return true;
    }
    if (!WriteFile(changes)) {
        return false;
    }
    if (forget_aspect) {
        if (!DropSettingLines(file_, kTrueAspectRatioKey)) {
            return false;
        }
        saved_.erase(kTrueAspectRatioKey);
    }
    for (const auto& [key, value] : changes) {
        saved_[key] = value;
    }
    return true;
}

bool LauncherSettings::SaveNow(const Values& values) {
    if (!WriteFile(values)) {
        return false;
    }
    for (const auto& [key, value] : values) {
        saved_[key] = value;
        pending_[key] = value;
    }
    return true;
}

void LauncherSettings::ResetToDefaults() {
    for (const ManagedSetting& setting : ManagedSettings()) {
        if (!IsLauncherPlacementSetting(setting.key) && !IsOnlineSetting(setting.key) &&
            setting.key != kLegacyJapaneseNpcVoicesKey) {
            pending_[std::string(setting.key)] = std::string(setting.default_value);
        }
    }
    // Its default follows the aspect ratio (TrueAspectRatioSetting), so a stored Off would be a choice.
    pending_.erase(kTrueAspectRatioKey);
}

bool LauncherSettings::WriteFile(const Values& changes) {
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    if (!std::filesystem::exists(file_, ec)) {
        std::ofstream(file_) << kFileHeader;
    }
    trg::TextFileSettings file(Utf8(file_));
    for (const auto& [key, value] : changes) {
        file.Set(key, value);
    }
    const bool fold = legacy_renderer_ && !changes.contains(kRendererKey);
    if (fold) {
        file.Set(kRendererKey, migrated_renderer_);
    }
    if (!file.Save()) {
        return false;
    }
    if (legacy_renderer_ && !DropSettingLines(file_, DcpRenderer::LegacyVulkanCompatibilityKey)) {
        return false;
    }
    if (fold) {
        saved_[kRendererKey] = migrated_renderer_;
    }
    legacy_renderer_ = false;
    if (legacy_nintendo_) {
        for (const char* legacy_key : kLegacyNintendoControlsKeys) {
            if (!DropSettingLines(file_, legacy_key)) {
                return false;
            }
        }
        legacy_nintendo_ = false;
    }
    return true;
}

std::string FrameRateLabel(int fps) {
    if (fps == 0) {
        return "Unlimited";
    }
    if (fps == 60) {
        return "60 FPS (Original)";
    }
    return std::to_string(fps) + " FPS";
}

bool TurnCheatsOff(trg::SettingsStore& settings) {
    bool changed = false;
    for (const cheats::CheatInfo& cheat : cheats::kCheats) {
        if (settings.GetBool(cheat.key, cheats::kCheatDefault)) {
            settings.SetBool(cheat.key, false);
            changed = true;
        }
    }
    if (settings.GetBool(cheats::kLegacyMovementSpeedKey, false)) {
        settings.SetBool(cheats::kLegacyMovementSpeedKey, false);
        changed = true;
    }
    for (const char* key : {cheats::kMovementSpeedKey, cheats::kExperienceMultiplierKey, cheats::kDamageMultiplierKey}) {
        if (settings.Get(key, "1") != "1") {
            settings.Set(key, "1");
            changed = true;
        }
    }
    if (settings.Get(cheats::kDamageTakenKey, "100") != "100") {
        settings.Set(cheats::kDamageTakenKey, "100");
        changed = true;
    }
    return changed;
}

bool NormalizeTextLanguage(trg::SettingsStore& settings, std::span<const TextLanguage> languages) {
    const std::string saved = settings.Get(kTextLanguageKey, languages.front().key);
    const std::string_view effective = ResolveTextLanguage(languages, saved).key;
    if (saved == effective) {
        return false;
    }
    settings.Set(kTextLanguageKey, std::string(effective));
    return true;
}

namespace {

bool SetsLauncherLanguage(std::string_view game_language_key) {
    return game_language_key == kEnglishKey || game_language_key == kPortugueseBrazilKey;
}

} // namespace

std::string_view LauncherLanguageKey(const trg::SettingsStore& settings, std::string_view game_language_key) {
    if (SetsLauncherLanguage(game_language_key)) {
        return game_language_key;
    }
    return settings.Get(kLauncherLanguageKey) == kPortugueseBrazilKey ? kPortugueseBrazilKey : kEnglishKey;
}

bool RememberLauncherLanguage(trg::SettingsStore& settings, std::string_view game_language_key) {
    if (!SetsLauncherLanguage(game_language_key) || settings.Get(kLauncherLanguageKey) == game_language_key) {
        return false;
    }
    settings.Set(kLauncherLanguageKey, std::string(game_language_key));
    return true;
}

bool LauncherWanted(bool game_ready, bool show_setting, bool shift_held, bool skip_once) {
    if (!game_ready) {
        return true;
    }
    return !skip_once && (shift_held || show_setting);
}

bool AspectRatioIsAutomatic(const trg::SettingsStore& settings) {
    return dcp_aspect_is_auto(settings.Get(kAspectRatioKey, kDefaultAspectRatio).c_str()) != 0;
}

bool TrueAspectRatioSetting(const LauncherSettings& settings) {
    if (!settings.Has(kTrueAspectRatioKey)) {
        return AspectRatioIsAutomatic(settings);
    }
    return settings.GetBool(kTrueAspectRatioKey, false);
}

} // namespace dcp

extern "C" int dcp_render_resolution(const char* settings_file, const char* image_dir) {
    using namespace dcp;
    if (RestrictedToNativeResolution(BuildOfImageDir(image_dir))) {
        return 0;
    }
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return dcp_resolution_index(settings.Get(kRenderResolutionKey, kNativeResolution).c_str());
}

extern "C" int dcp_aspect_ratio_for(const char* settings_file, const char* image_dir, int display_width,
                                    int display_height) {
    using namespace dcp;
    if (RestrictedToNativeResolution(BuildOfImageDir(image_dir))) {
        return 0;
    }
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return dcp_aspect_resolve(settings.Get(kAspectRatioKey, kDefaultAspectRatio).c_str(), display_width, display_height);
}

extern "C" int dcp_aspect_ratio(const char* settings_file, const char* image_dir) {
    return dcp_aspect_ratio_for(settings_file, image_dir, 0, 0);
}

extern "C" int dcp_aspect_ratio_is_auto(const char* settings_file, const char* image_dir) {
    using namespace dcp;
    if (RestrictedToNativeResolution(BuildOfImageDir(image_dir))) {
        return 0;
    }
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return AspectRatioIsAutomatic(settings) ? 1 : 0;
}

#ifndef __ANDROID__
extern "C" int dcp_display_size(const char* settings_file, int* width, int* height) {
    using namespace dcp;
    if (width) *width = 0;
    if (height) *height = 0;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    const bool video_was_ready = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    if (!video_was_ready && !SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        return 0;
    }
    const std::vector<Display> displays = ListDisplays();
    const Display* display = DisplayForSetting(displays, settings.GetInt(kMonitorKey, 1));
    const bool known = display && display->bounds.w > 0 && display->bounds.h > 0;
    if (known) {
        if (width) *width = display->bounds.w;
        if (height) *height = display->bounds.h;
    }
    if (!video_was_ready) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    return known ? 1 : 0;
}
#endif

extern "C" unsigned dcp_saved_cheats(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    unsigned mask = 0;
    for (const cheats::CheatInfo& cheat : cheats::kCheats) {
        if (settings.GetBool(cheat.key, cheats::kCheatDefault)) {
            mask |= cheats::Bit(cheat.cheat);
        }
    }
    return mask;
}

extern "C" int dcp_saved_experience_multiplier(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return cheats::ExperienceMultiplierFromSaved(settings.Get(cheats::kExperienceMultiplierKey, "1"));
}

extern "C" int dcp_saved_damage_taken(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return cheats::DamageTakenFromSaved(settings.Get(cheats::kDamageTakenKey, "100"));
}

extern "C" int dcp_saved_damage_multiplier(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return cheats::DamageMultiplierFromSaved(settings.Get(cheats::kDamageMultiplierKey, "1"));
}

extern "C" int dcp_saved_movement_speed(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    if (settings.Has(cheats::kMovementSpeedKey)) {
        return cheats::MovementSpeedFromSaved(settings.Get(cheats::kMovementSpeedKey));
    }
    return cheats::MovementSpeedFromLegacy(settings.Get(cheats::kLegacyMovementSpeedKey));
}

namespace dcp {

std::string VoiceLanguageSetting(const LauncherSettings& settings) {
    const int saved = settings.Has(kVoiceLanguageKey)
                          ? dcp_voice_language_parse(settings.Get(kVoiceLanguageKey, "").c_str())
                          : -1;
    const int legacy = settings.Has(kLegacyJapaneseNpcVoicesKey) && settings.GetBool(kLegacyJapaneseNpcVoicesKey, false);
    return dcp_voice_language_key(dcp_voice_language_resolve(saved, legacy));
}

} // namespace dcp

extern "C" int dcp_voice_language(const char* settings_file) {
    using namespace dcp;
    if (!settings_file || !*settings_file) {
        return DCP_VOICE_DEFAULT;
    }
    const LauncherSettings settings(PathFromUtf8(settings_file));
    return dcp_voice_language_parse(VoiceLanguageSetting(settings).c_str());
}

extern "C" int dcp_true_ultrawide(const char* settings_file) {
    using namespace dcp;
    if (!settings_file || !*settings_file) {
        return 0;
    }
    const LauncherSettings settings(PathFromUtf8(settings_file));
    return settings.GetBool(kTrueUltrawideKey, false) ? 1 : 0;
}

extern "C" int dcp_true_aspect_ratio(const char* settings_file) {
    using namespace dcp;
    if (!settings_file || !*settings_file) {
        return 0;
    }
    const LauncherSettings settings(PathFromUtf8(settings_file));
    return TrueAspectRatioSetting(settings) ? 1 : 0;
}

extern "C" int dcp_camera_mode(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return advanced_camera_mode_or_default(advanced_camera_mode_from_key(settings.Get(kCameraModeKey, "original").c_str()));
}

extern "C" int dcp_camera_zoom(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return advanced_camera_zoom_or_default(advanced_camera_zoom_from_key(settings.Get(kCameraZoomKey, "dynamic").c_str()));
}

extern "C" int dcp_skip_intro(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kSkipIntroKey, false) ? 1 : 0;
}

extern "C" int dcp_touchscreen_direct_touch(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    const std::string mode = settings.Get(kTouchscreenModeKey, kTouchscreenModePs4Touchpad);
    return dcp_touchscreen_mode_from_value(mode.c_str()) == DCP_TOUCHSCREEN_MODE_PS_VITA_DIRECT_TOUCH ? 1 : 0;
}

extern "C" int dcp_japanese_menu_buttons(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kJapaneseMenuButtonsKey, false) ? 1 : 0;
}

extern "C" int dcp_controller_rumble(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kControllerRumbleKey, true) ? 1 : 0;
}

extern "C" int dcp_nintendo_controls(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kNintendoControlsKey, false) ? 1 : 0;
}

extern "C" int dcp_unlock_gallery(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kUnlockGalleryKey, false) ? 1 : 0;
}

extern "C" int dcp_enable_boss_battle(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kEnableBossBattleKey, false) ? 1 : 0;
}

extern "C" int dcp_ai_companion_cooking(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kAiCompanionCookingKey, false) ? 1 : 0;
}

extern "C" int dcp_stop_cooking_timer(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kStopCookingTimerKey, false) ? 1 : 0;
}

extern "C" int dcp_share_boss_battle_statistics(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kShareBossBattleStatisticsKey, false) ? 1 : 0;
}

extern "C" int dcp_share_device_diagnostics(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kShareDeviceDiagnosticsKey, false) ? 1 : 0;
}

extern "C" int dcp_leaderboards_publish(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return LeaderboardsPublishing(settings) ? 1 : 0;
}

extern "C" unsigned dcp_endgame_unlocks(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return (settings.GetBool(kUnlockLabyrinthKey, false) ? 1u : 0u) | (settings.GetBool(kUnlockUltimateTowerKey, false) ? 2u : 0u);
}

static int ForcedEarlyStoryOnline() {
    const char* forced = std::getenv("DCP_EARLY_STORY_ONLINE");
    if (!forced || !*forced) return -1;
    if (!std::strcmp(forced, "1") || !std::strcmp(forced, "on") || !std::strcmp(forced, "true")) return 1;
    if (!std::strcmp(forced, "0") || !std::strcmp(forced, "off") || !std::strcmp(forced, "false")) return 0;
    return -1;
}

extern "C" int dcp_early_story_online(const char* settings_file) {
    using namespace dcp;
    if (const int forced = ForcedEarlyStoryOnline(); forced >= 0) return forced;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.GetBool(kEarlyStoryOnlineKey, false) ? 1 : 0;
}

extern "C" const char* dcp_early_story_online_source(const char* settings_file) {
    using namespace dcp;
    if (ForcedEarlyStoryOnline() >= 0) return "environment";
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return settings.Get(kEarlyStoryOnlineKey).empty() ? "default" : "persisted";
}

extern "C" unsigned dcp_skip_offers(const char* settings_file) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    return (settings.GetBool(kStorySkipOfferKey, false) ? 1u : 0u) | (settings.GetBool(kTutorialSkipOfferKey, false) ? 2u : 0u);
}

extern "C" int dcp_detailed_logging(const char* settings_file) {
    using namespace dcp;
    if (!settings_file || !*settings_file) {
        return 1;
    }
    const LauncherSettings settings(PathFromUtf8(settings_file));
    return settings.GetBool(kDetailedLoggingKey, true) ? 1 : 0;
}

namespace dcp {
namespace {

const char* OnOff(bool on) { return on ? "on" : "off"; }

} // namespace

std::string SettingsSummary(const LauncherSettings& settings, const GameBuild* build,
                            std::span<const TextLanguage> languages, const DcpRunSettings* run) {
    std::string out;
    const auto line = [&out](const std::string& text) { out += "Settings: " + text + "\n"; };
    const char* build_label = run ? run->game_build : build ? build->label : nullptr;
    line("Dragon's Crown Pro PC v" + net::port_version() + ", " + net::host_platform() + ", online protocol " +
         std::to_string(net::kOnlineProtocolVersion) + ", game build " +
         (build_label ? build_label : "not a supported build"));

    if (!SameLanguages(languages, TextLanguagesOf(build))) {
        line(std::string("Menu & Subtitles languages in ") + build->translation->archive + ": " + LanguageNames(languages));
    }
    const std::string saved_language = settings.Get(kTextLanguageKey);
    const TextLanguage& language = ResolveTextLanguage(languages, saved_language);
    if (const std::string note = UnavailableLanguageNote(saved_language, language); !note.empty()) {
        line(note);
    }

    bool online_play = run && run->online_play;
    if (!run) {
        net::OnlineConfig online = ReadOnlineConfig(settings.file());
        net::apply_environment(online);
        online_play = online.enabled;
    }
    line(online_play ? std::string("Online Play on, Ping display ") + OnOff(settings.GetBool(kPingDisplayKey, false)) +
                           ", cheats locked for Online Play"
                     : std::string("Online Play off"));

    const std::string mode = settings.Get(kDisplayModeKey, "windowed");
    line(std::string("Window ") + (mode == "borderless" ? "Borderless Fullscreen" : "Windowed") + ", frame rate " +
         FrameRateLabel(std::atoi(settings.Get(kFrameRateKey, "60").c_str())) + ", frame counter " +
         OnOff(settings.GetBool(kShowFrameCounterKey, false)) + ", frame rate in title " +
         OnOff(settings.GetBool(kShowFpsTitleKey, false)) + ", render resolution in title " +
         OnOff(settings.GetBool(kShowResolutionTitleKey, false)));

    const bool ultrawide = settings.GetBool(kTrueUltrawideKey, false);
    if (run) {
        line("Render resolution " + std::to_string(run->render_width) + "x" + std::to_string(run->render_height) + " (" +
             run->render_resolution + "), aspect ratio " + run->aspect_ratio + ", True Ultrawide " +
             OnOff(run->true_ultrawide_effective) + (ultrawide && !run->true_ultrawide_effective ? " (requested on)" : ""));
    } else {
        line("Render resolution " + settings.Get(kRenderResolutionKey, kNativeResolution) + ", aspect ratio " +
             settings.Get(kAspectRatioKey, kDefaultAspectRatio) + ", True Ultrawide requested " + OnOff(ultrawide));
    }
    if (TrueAspectRatioSetting(settings)) {
        line(std::string("True Aspect Ratio requested on") +
             (run ? std::string(", ") + (run->true_aspect_effective ? "in effect" : "not in effect") : std::string()));
    }

    const bool voices_supported = SupportsVoiceLanguage(build);
    line(std::string("Menu & Subtitles ") + std::string(language.name) + ", Voice Language " +
         (voices_supported ? dcp_voice_language_name(dcp_voice_language_parse(VoiceLanguageSetting(settings).c_str()))
                           : "unsupported") +
         ", Arachnophobia Safe Mode " + OnOff(settings.GetBool(kArachnophobiaSafeModeKey, false)));

    const bool story = run ? (run->skip_offers & 1u) != 0 : settings.GetBool(kStorySkipOfferKey, false);
    const bool tutorial = run ? (run->skip_offers & 2u) != 0 : settings.GetBool(kTutorialSkipOfferKey, false);
    const bool intro = run ? run->skip_intro != 0 : settings.GetBool(kSkipIntroKey, false);
    const bool buttons = run ? run->japanese_menu_buttons != 0 : settings.GetBool(kJapaneseMenuButtonsKey, false);
    const bool gallery = run ? run->unlock_gallery != 0 : settings.GetBool(kUnlockGalleryKey, false);
    const bool labyrinth = run ? (run->endgame_unlocks & 1u) != 0 : settings.GetBool(kUnlockLabyrinthKey, false);
    const bool ultimate_tower = run ? (run->endgame_unlocks & 2u) != 0 : settings.GetBool(kUnlockUltimateTowerKey, false);
    line(std::string("Skip Intro ") + OnOff(intro) + ", Japanese Menu Buttons " + OnOff(buttons) + ", Story Skip Offer " + OnOff(story) + ", Tutorial Skip Offer " +
         OnOff(tutorial) + ", Unlock Gallery " + OnOff(gallery) + ", Boss Battle " +
         OnOff(settings.GetBool(kEnableBossBattleKey, false)) + ", Share Boss Battle Statistics " +
         OnOff(settings.GetBool(kShareBossBattleStatisticsKey, false)) + ", Unlock Labyrinth of Chaos " + OnOff(labyrinth) +
         ", Unlock Ultimate + Tower of Mirages " + OnOff(ultimate_tower) +
         ", overlay programs " +
         (kSeparateGameProcessAvailable ? OnOff(settings.GetBool(kAllowOverlayProgramsKey, false)) : "unsupported"));
    return out;
}

} // namespace dcp

extern "C" void dcp_log_settings_summary(const char* settings_file, const char* image_dir, const char* app0,
                                         const DcpRunSettings* run) {
    using namespace dcp;
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    const GameBuild* build = BuildOfImageDir(image_dir);
    const std::vector<TextLanguage> languages = InstalledTextLanguages(PathFromUtf8(app0 ? app0 : ""), build);
    std::fputs(SettingsSummary(settings, build, languages, run).c_str(), stdout);
}

extern "C" int dcp_text_language_is_portuguese_brazil(const char* settings_file, const char* image_dir, const char* app0) {
    using namespace dcp;
    const GameBuild* build = BuildOfImageDir(image_dir);
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    const std::vector<TextLanguage> languages = InstalledTextLanguages(PathFromUtf8(app0 ? app0 : ""), build);
    return ResolveTextLanguage(languages, settings.Get(kTextLanguageKey)).key == kPortugueseBrazilKey;
}

extern "C" void dcp_text_language_key(const char* settings_file, const char* image_dir, const char* app0, char* out,
                                      size_t size) {
    using namespace dcp;
    if (!out || !size) return;
    const GameBuild* build = BuildOfImageDir(image_dir);
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    const std::vector<TextLanguage> languages = InstalledTextLanguages(PathFromUtf8(app0 ? app0 : ""), build);
    const std::string_view key = ResolveTextLanguage(languages, settings.Get(kTextLanguageKey)).key;
    std::snprintf(out, size, "%.*s", int(key.size()), key.data());
}

extern "C" int dcp_text_language(const char* settings_file, const char* image_dir, const char* app0) {
    using namespace dcp;
    const GameBuild* build = BuildOfImageDir(image_dir);
    const LauncherSettings settings(PathFromUtf8(settings_file ? settings_file : ""));
    const std::vector<TextLanguage> languages = InstalledTextLanguages(PathFromUtf8(app0 ? app0 : ""), build);
    return ResolveTextLanguage(languages, settings.Get(kTextLanguageKey)).ps4_id;
}
