// The supported game builds. scripts/game_profiles.py mirrors the identity fields; tests/launcher_tests.cpp checks they agree.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "dcp_resolution.h"

namespace dcp {

inline constexpr char kGameTitle[] = "Dragon's Crown Pro";
inline constexpr char kPortRepository[] = "github.com/saulob/dragons-crown-pro-pc";
inline constexpr char kAuthorUrl[] = "https://github.com/saulob";
inline constexpr char kSponsorUrl[] = "https://github.com/sponsors/saulob";

// A package of a build, by its param.sfo APP_VER and VERSION. An update (CATEGORY gp) is applied over the packages
// before it.
struct PackageLayer {
    const char* app_ver;
    const char* sfo_version;
    bool update;
};

inline constexpr std::string_view kPortugueseBrazilKey = "brazilian_portuguese";
inline constexpr std::string_view kEnglishKey = "english";
inline constexpr std::string_view kPortEnglish = "en"; // TextLanguage::translation of the port's English text
inline constexpr std::string_view kPortPortugueseBrazil = "pt-BR";
inline constexpr std::string_view kRussianKey = "russian";
inline constexpr std::string_view kPortRussian = "ru";
inline constexpr std::string_view kKoreanKey = "korean";
inline constexpr std::string_view kPortKorean = "ko";

// A system language the game can be told for its menus and subtitles; a build lists the ones its executable maps.
struct TextLanguage {
    std::string_view key;
    std::string_view name;
    int ps4_id;
    std::string_view suffix; // of its files in the regional archive (msgsheet/SystemMsg_FR.fms); empty when not there
    std::string_view translation = {}; // the port's translation laid over the suffix's sheets (localization/<translation>)
};

// Which of a translation's visual patches a build takes: the USA packs' *_Add atlases, or the base stage files.
enum class VisualSet { kEnglishSlot, kBaseStage };

// Where the build's main font takes the Russian letters (src/cyrillic_glyphs.h).
struct CyrillicFont {
    std::string_view entry; // the main font in the profile's archive
    uint16_t probe;         // a character only that font has in its executable
    int cells;              // CyrillicCells
};

// Where the build's main font takes the Hangul syllables of the port's Korean (src/hangul_glyphs.h); empty entry: not offered.
struct HangulFont {
    std::string_view entry; // the main font in the profile's archive
    uint16_t probe;         // a character only that font has in its executable
};

// How the port's translation is served on a build. One profile serves every build sharing its archive and sheets.
struct TranslationProfile {
    std::span<const TextLanguage> offered; // the native languages and the port's, as the launcher lists them
    const char* archive;                   // the archive holding the translated slot's sheets
    std::string_view source;               // localization/<translation>/sources/<source>.json; empty: English, the corpus's own hashes
    std::string_view font_entry;           // the font that lacks the translation's letters; empty when it has them
    uint16_t font_probe;                   // a character only that font has in its executable
    const char* visual_archive;            // the archive holding the stage files the visual patches target
    VisualSet visuals;
    CyrillicFont cyrillic;
    HangulFont hangul = {};
};

struct GameBuild {
    const char* title_id;
    const char* content_id;
    const char* version;          // the profile version: the preparation marker's "version"
    const char* folder;           // under game\prepared and game\image; distinct for each build
    const char* eboot_sha256;     // lower-case hex of the finished game's eboot.bin
    const char* regional_archive; // nullptr when the build has none
    std::span<const char* const> extra_files; // the other files of the build's update, required like the archive
    const char* label;            // the name the log, the launcher and the loader show
    const char* region;
    bool cheats;                  // the native cheat hooks are validated for this build
    bool xbox_prompts;            // the Xbox prompt patch fits this build's button atlases; an update's are checked too
    bool voice_language;          // the Voice Language sites are located and verified in this build's executable
    bool true_ultrawide;          // dcp_pass_ortho_sites are verified in this build's executable
    std::span<const PackageLayer> layers; // base package first; the last layer is the finished game
    std::span<const DcpResolutionSite> resolution_sites;
    std::span<const TextLanguage> text_languages; // the game's own languages; the first is the default
    const TranslationProfile* translation;
    bool resolution_by_signature = false;
    bool keep_base_languages = false; // an update's regional archive is laid over the base's, which keeps its language slots
    bool features_by_signature = false; // cheats and True Ultrawide are found by structural locators, not tables
    bool exit_game = true;            // the title menu's Exit Game row is installed from structural locators
    bool unlock_gallery = true;       // the Gallery list builder is found by signature (src/gallery_unlock.h)
    bool check_prompt_fit = false;    // no copy of this base's atlases was read: Xbox is offered only while they fit the patch
    bool boss_battle = true;          // src/boss_battle_hook.c lists this build's sites or finds them by signature
    const char* eboot_canonical_sha256 = nullptr; // canonical executable SHA-256 fallback; nullptr if unavailable
    bool ai_companion_cooking = false; // src/ai_cooking_hooks.c locates this build's camp sites
};

// The supported builds, US first.
std::span<const GameBuild> SupportedBuilds();

// The finished game's layer: its param.sfo is the one of the installed game.
const PackageLayer& FinishedLayer(const GameBuild& build);

// The finished package's APP_VER and VERSION, formatted for display (01.00 becomes 1.00).
std::string BuildMetadataText(const GameBuild& build);

// The build's label and region for display.
std::string BuildDisplayName(const GameBuild& build);

// The build whose base package a build's update is laid over, or nullptr when the build has no update.
const GameBuild* BaseBuildOf(const GameBuild& build, std::span<const GameBuild> builds = SupportedBuilds());

// True when the build's executable has no verified render resolution sites: it then runs only at its native 16:9 size.
// The launcher hides and the loader refuses the custom Render resolution and Aspect Ratio for such a build; the unknown
// build (nullptr) is not restricted here, and the loader refuses to patch it anyway.
bool RestrictedToNativeResolution(const GameBuild* build);

// True when the build has no site tables: its sites were never read from an image here, only searched for at run time.
inline bool SitesOnlySearched(const GameBuild& build) {
    return build.resolution_by_signature;
}

// The languages offered for the build, the port's included; the Western ones when the build is not known.
std::span<const TextLanguage> TextLanguagesOf(const GameBuild* build);

// True when the build's English is the port's built-in text, not a slot of its own.
inline bool OffersPortEnglish(const GameBuild* build) {
    if (build == nullptr) {
        return false;
    }
    for (const TextLanguage& language : TextLanguagesOf(build)) {
        if (language.translation == kPortEnglish) {
            return true;
        }
    }
    return false;
}

// True when the build offers Voice Language.
inline bool SupportsVoiceLanguage(const GameBuild* build) {
    return build != nullptr && build->voice_language;
}

// False only for a known build without the cheat hooks; the unknown build is not restricted here, and the loader
// installs no hook in it anyway.
inline bool CheatsAvailable(const GameBuild* build) {
    return build == nullptr || build->cheats;
}

// False only for a known build without a validated Gallery list builder; the unknown build is not restricted here, and
// the loader installs no hook in it anyway.
inline bool UnlockGalleryAvailable(const GameBuild* build) {
    return build == nullptr || build->unlock_gallery;
}

// False only for a known build whose Boss Battle sites are neither listed nor searched for; the unknown build is not
// restricted here, and the loader installs no hook in it anyway.
inline bool BossBattleAvailable(const GameBuild* build) {
    return build == nullptr || build->boss_battle;
}

// Only a build whose camp sites src/ai_cooking_hooks.c locates; the unknown build gets no hook.
inline bool AiCompanionCookingAvailable(const GameBuild* build) {
    return build != nullptr && build->ai_companion_cooking;
}

// Stop Cooking Timer follows the camp through AI Companion Cooking's camp hook; src/cooking_timer.c locates its own
// timer site on the same builds.
inline bool StopCookingTimerAvailable(const GameBuild* build) {
    return AiCompanionCookingAvailable(build);
}

// False only for a known build whose pass projection sites are not verified; the unknown build is not restricted here,
// and the loader refuses to patch it anyway.
inline bool TrueUltrawideAvailable(const GameBuild* build) {
    return build == nullptr || build->true_ultrawide;
}

// The language of a saved key among `languages` (not empty); the first when the key is not one of them.
const TextLanguage& ResolveTextLanguage(std::span<const TextLanguage> languages, std::string_view key);
// The build's language for a saved key; the build's default when the key is not one of its languages.
const TextLanguage& ResolveTextLanguage(const GameBuild* build, std::string_view key);
// The build's entry for the launcher language `key` (kEnglishKey or kPortugueseBrazilKey); English for any other key.
const TextLanguage& LauncherDisplayLanguage(const GameBuild* build, std::string_view key);

std::string SupportedBuildsText();

// Files every complete game folder has, whatever the build. The build's regional archive is required too.
inline constexpr const char* kSharedGameFiles[] = {
    "eboot.bin",
    "sce_discmap.plt",
    "DRACRO.CPK",
    "sce_module/libc.prx",
    "sce_module/libSceFios2.prx",
    "sce_module/libSceNpToolkit2.prx",
    "sce_sys/param.sfo",
};

// Linked after the eboot in this order: libc.prx needs libSceFios2.prx.
inline constexpr const char* kBundledModules[] = {"libc.prx", "libSceFios2.prx", "libSceNpToolkit2.prx"};

// Written last into a prepared game folder (scripts/game_view.py writes the same one).
inline constexpr char kPreparedMarker[] = ".dcp_view.json";

} // namespace dcp
