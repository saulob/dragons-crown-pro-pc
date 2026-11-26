// The supported-build parity gate (tools/test.ps1), without the game or any window.
//
// Every supported build must offer every GLOBAL feature of CUSA10454 1.00, and the launcher, the runtime and the contract
// below must agree on it. The test also fails when a build has no row, when an update loses anything its base offers,
// when a mapping is partial, ambiguous or overlapping, or when an unknown executable could reach a supported build's
// mapping. The automated contract (tests/parity) runs every build's production locators and installers on synthetic
// executables and needs no game file. Local boot images and prepared folders under build/image and game/prepared are
// read only and add evidence; a build without one passes on the contract.
//
// Stdout ends with PARITY-BUILD and PARITY-FEATURE lines that tools/test.ps1 turns into its summary.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "appearance_hooks.h"
#include "boss_battle.h"
#include "boss_battle_online.h"
#include "cheat_hooks.h"
#include "build_contract.h"
#include "comms_bridge.h"
#include "controller_prompts.h"
#include "cpk_patch.h"
#include "cyrillic_font.h"
#include "cyrillic_glyphs.h"
#include "dcp_launcher.h"
#include "dcp_resolution.h"
#include "early_story_online.h"
#include "endgame_unlocks.h"
#include "exit_game_hook.h"
#include "exit_game_text.h"
#include "fms_sheet.h"
#include "net/json.h"
#include "game_translation.h"
#include "hangul_glyphs.h"
#include "latin_glyphs.h"
#include "gallery_unlock.h"
#include "kraken_fix.h"
#include "touch_absolute.h"
#include "feature_sites.h"
#include "game_files.h"
#include "game_patches.h"
#include "game_profile.h"
#include "lzcnt_compat.h"
#include "voice_language_resources.h"
#include "net/online_version.h"
#include "runtime_cheats.h"
#include "menu_buttons.h"
#include "network_access.h"
#include "party_hook.h"
#include "save_discovery.h"
#include "skip_intro.h"
#include "skip_offers.h"
#include "startup_save_hook.h"
#include "system_type_hook.h"
#include "text_languages.h"
#include "ultrawide_hooks.h"
#include "voice_hooks.h"

namespace fs = std::filesystem;
using namespace dcp;

namespace {

int g_checks = 0, g_failures = 0;
std::string g_scope = "contract";
std::map<std::string, int> g_scope_failures;

#define CHECK(cond)                                                                   \
    do {                                                                              \
        ++g_checks;                                                                   \
        if (!(cond)) {                                                                \
            std::printf("FAIL [%s] line %d: %s\n", g_scope.c_str(), __LINE__, #cond); \
            ++g_failures;                                                             \
            ++g_scope_failures[g_scope];                                              \
        }                                                                             \
    } while (0)

enum class Mapping { kNone, kTable, kSignature };

std::string Key(const GameBuild& build) {
    return std::string(build.title_id) + "-" + build.version;
}

std::string ReadText(const char* relative) {
    std::ifstream in(fs::path(DCP_SOURCE_DIR) / relative, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

template <typename Records>
bool Listed(const Records& records, const GameBuild& build) {
    return std::any_of(std::begin(records), std::end(records),
                       [&](const auto& record) { return std::string_view(record.build) == build.label; });
}

const GuestImageId* ImageOf(const GameBuild& build) {
    for (const LzcntBuild& record : lzcnt_builds) {
        if (std::string_view(record.build) == build.label) {
            return &record.image;
        }
    }
    for (const StartupSaveRecord& record : startup_save_records) {
        if (std::string_view(record.build) == build.label) {
            return &record.image;
        }
    }
    return nullptr;
}

bool HasSkipTable(const GameBuild& build) {
    uint64_t story = 0, tutorial = 0;
    const unsigned char none[1] = {0};
    return skip_offers_locate(none, 0, Key(build).c_str(), &story, &tutorial) == 1;
}

bool HasIntroTable(const GameBuild& build) {
    SkipIntroSites sites{};
    const unsigned char none[1] = {0};
    return skip_intro_locate(none, 0, Key(build).c_str(), &sites) == 1;
}

bool HasGalleryTable(const GameBuild& build) {
    uint64_t site = 0;
    const unsigned char none[1] = {0};
    return gallery_unlock_locate(none, 0, Key(build).c_str(), &site) == 1;
}

bool HasEndgameTable(const GameBuild& build) {
    EndgameSites sites;
    const unsigned char none[1] = {0};
    return endgame_unlocks_locate(none, 0, Key(build).c_str(), &sites) == 1;
}

bool HasButtonsTable(const GameBuild& build) {
    MenuButtonSites sites;
    const unsigned char none[1] = {0};
    return menu_buttons_locate(none, 0, Key(build).c_str(), &sites) == 1;
}

// The first supported build whose tables name this image: a build whose executable is byte-identical to an earlier
// build's (CUSA10454 1.01) runs through that build's tables.
const GameBuild& ImageOwner(const GameBuild& build, uint64_t size, uint64_t entry) {
    for (const GameBuild& candidate : SupportedBuilds()) {
        const GuestImageId* id = ImageOf(candidate);
        if (id && id->size == size && id->entry == entry) return candidate;
    }
    return build;
}

bool IsUs100(const GameBuild& build) {
    const GuestImageId* id = ImageOf(build);
    return id && id->size == cheats::kSupportedImage.size && id->entry == cheats::kSupportedImage.entry;
}

// What the profile and the runtime tables provide, feature by feature.
struct Capabilities {
    bool cheats = false, xbox_prompts = false, voice_language = false, true_ultrawide = false, custom_resolution = false;
    Mapping resolution = Mapping::kNone, skip_offers = Mapping::kNone, skip_intro = Mapping::kNone, menu_buttons = Mapping::kNone, unlock_gallery = Mapping::kNone, system_type = Mapping::kNone,
            lzcnt = Mapping::kNone, startup_save = Mapping::kNone, endgame = Mapping::kNone, boss_battle = Mapping::kNone;
    std::string languages, translations;
};

Capabilities CapabilitiesOf(const GameBuild& build) {
    Capabilities caps;
    caps.cheats = build.cheats;
    caps.xbox_prompts = build.xbox_prompts;
    caps.voice_language = SupportsVoiceLanguage(&build);
    caps.true_ultrawide = TrueUltrawideAvailable(&build);
    caps.custom_resolution = !RestrictedToNativeResolution(&build);
    caps.resolution = !build.resolution_sites.empty() ? Mapping::kTable
                      : build.resolution_by_signature ? Mapping::kSignature
                                                      : Mapping::kNone;
    const auto table_or_search = [&](bool listed) { return listed ? Mapping::kTable : Mapping::kSignature; };
    caps.skip_offers = table_or_search(HasSkipTable(build));
    caps.skip_intro = table_or_search(HasIntroTable(build));
    caps.menu_buttons = table_or_search(HasButtonsTable(build));
    caps.unlock_gallery = table_or_search(HasGalleryTable(build));
    caps.endgame = table_or_search(HasEndgameTable(build));
    caps.boss_battle = boss_battle_build_listed(Key(build).c_str())     ? Mapping::kTable
                       : boss_battle_build_searched(Key(build).c_str()) ? Mapping::kSignature
                                                                        : Mapping::kNone;
    caps.system_type = table_or_search(Listed(system_type_records, build));
    caps.lzcnt = table_or_search(Listed(lzcnt_builds, build));
    caps.startup_save = Listed(startup_save_records, build) ? Mapping::kTable : Mapping::kNone;
    for (const TextLanguage& language : TextLanguagesOf(&build)) {
        std::string& list = language.translation.empty() ? caps.languages : caps.translations;
        list += (list.empty() ? "" : " ") + std::string(language.key);
    }
    return caps;
}

// The PC-port features CUSA10454 1.00 defines. GLOBAL: every supported build must offer it, Voice Language included.
enum Feature : size_t {
    kCheats,
    kOnlinePlay,
    kTrueUltrawide,
    kRenderResolution,
    kAspectRatio,
    kStorySkip,
    kTutorialSkip,
    kSkipIntro,
    kMenuButtons,
    kLzcnt,
    kArachnophobia,
    kController,
    kKeyboard,
    kGraphics,
    kSaveLoad,
    kXboxPrompts,
    kVoiceLanguage,
    kExitGame,
    kUnlockGallery,
    kBrazilianPortuguese,
    kEnglishAvailable,
    kEnglishReady,
    kEnglishPort,
    kRussian,
    kBossBattle,
    kEndgameUnlocks,
    kFeatureCount
};

const char* const kFeatureNames[kFeatureCount] = {
    "Cheats",     "Online Play", "True Ultrawide", "Render resolution",       "Aspect Ratio",
    "Story Skip", "Tutorial Skip", "Skip Intro", "Japanese Menu Buttons", "LZCNT compatibility", "Arachnophobia Safe Mode", "Controller",
    "Keyboard",   "Graphics",    "Save/load",      "Xbox prompts",            "Voice Language", "Exit Game", "Unlock Gallery",
    "Brazilian Portuguese", "English available", "English ready", "Port English supported", "Russian", "Boss Battle",
    "Unlock Labyrinth + Ultimate/Tower"};

// One row per supported build: only what may differ by region. Every other feature is GLOBAL and has no column.
struct Contract {
    const char* label;
    Mapping startup_save;        // the startup save step, on the builds that list its exact sites
    const char* languages;       // the regional base's languages; an update keeps all of them
};

constexpr Mapping T = Mapping::kTable, N = Mapping::kNone;
const char* const kWestern = "english french german italian spanish";
const char* const kAsia = "traditional_chinese korean";

const Contract kContracts[] = {
    {"CUSA10454 1.00 USA", N, kWestern},
    {"CUSA10454 1.01 USA", N, kWestern},
    {"CUSA07001 1.00 Japan", T, "japanese"},
    {"CUSA07001 1.02 Japan", T, "japanese"},
    {"CUSA07001 1.03 Japan", T, "japanese"},
    {"CUSA10209 1.00 Asia/Hong Kong", N, kAsia},
    {"CUSA10209 1.02 Asia/Hong Kong", N, kAsia},
    {"CUSA10487 1.03 Europe", T, kWestern},
};

// Each update's chain: the base it must match, then the siblings that must match each other.
struct Chain {
    const char* update;
    const char* base;
};
const Chain kChains[] = {
    {"CUSA10454 1.01 USA", "CUSA10454 1.00 USA"},
    {"CUSA07001 1.02 Japan", "CUSA07001 1.00 Japan"},
    {"CUSA07001 1.03 Japan", "CUSA07001 1.00 Japan"},
    {"CUSA10209 1.02 Asia/Hong Kong", "CUSA10209 1.00 Asia/Hong Kong"},
};

const GameBuild* FindBuild(std::string_view label) {
    for (const GameBuild& build : SupportedBuilds()) {
        if (label == build.label) {
            return &build;
        }
    }
    return nullptr;
}

// Port English is NOT APPLICABLE where the build has an English slot of its own.
bool NativeEnglish(const Contract& row) {
    return std::string_view(row.languages).find("english") != std::string_view::npos;
}

const Contract* FindContract(std::string_view label) {
    for (const Contract& row : kContracts) {
        if (label == row.label) {
            return &row;
        }
    }
    return nullptr;
}

// What the loader reads for a build, filled as dcp_game_build fills it.
DcpGameBuild LoaderView(const GameBuild& build) {
    DcpGameBuild game{};
    game.label = build.label;
    game.cheats = build.cheats;
    game.voice_language = build.voice_language;
    game.true_ultrawide = build.true_ultrawide;
    game.resolution_sites = build.resolution_sites.data();
    game.resolution_site_count = build.resolution_sites.size();
    game.resolution_by_signature = build.resolution_by_signature;
    game.features_by_signature = build.features_by_signature;
    game.exit_game = build.exit_game;
    game.unlock_gallery = build.unlock_gallery;
    game.title_id = build.title_id;
    game.version = build.version;
    return game;
}

// The loader's own view, from an image.json naming the build.
bool LoaderBuild(const GameBuild& build, DcpGameBuild& game) {
    const fs::path dir = fs::temp_directory_path() / "dcp_build_parity_gate";
    fs::create_directories(dir);
    std::ofstream(dir / "image.json") << "{\n  \"title_id\": \"" << build.title_id << "\",\n  \"eboot_sha256\": \""
                                      << build.eboot_sha256 << "\",\n  \"app_ver\": \"" << FinishedLayer(build).app_ver
                                      << "\"\n}";
    game = {};
    const bool found = dcp_game_build(dir.string().c_str(), &game) == 1;
    fs::remove_all(dir);
    return found;
}

bool SameView(const DcpGameBuild& a, const DcpGameBuild& b) {
    return std::string_view(a.label) == b.label && a.cheats == b.cheats && a.voice_language == b.voice_language &&
           a.true_ultrawide == b.true_ultrawide && a.resolution_sites == b.resolution_sites &&
           a.resolution_site_count == b.resolution_site_count && a.resolution_by_signature == b.resolution_by_signature &&
           a.features_by_signature == b.features_by_signature && a.exit_game == b.exit_game &&
           a.unlock_gallery == b.unlock_gallery &&
           std::string_view(a.title_id) == b.title_id &&
           std::string_view(a.version) == b.version;
}

// What the launcher shows for the build, through the helpers launcher.cpp gates with. A feature without a helper has no
// build gate in the launcher, which TestGateConsistency enforces.
bool LauncherOffers(const GameBuild& build, Feature feature) {
    switch (feature) {
    case kCheats:
        return CheatsAvailable(&build);
    case kTrueUltrawide:
        return TrueUltrawideAvailable(&build);
    case kRenderResolution:
    case kAspectRatio:
        return !RestrictedToNativeResolution(&build);
    case kXboxPrompts:
        return build.xbox_prompts;
    case kVoiceLanguage:
        return SupportsVoiceLanguage(&build);
    case kUnlockGallery:
        return UnlockGalleryAvailable(&build);
    case kBossBattle:
        return BossBattleAvailable(&build);
    case kBrazilianPortuguese: {
        const std::span<const TextLanguage> languages = TextLanguagesOf(&build);
        return std::any_of(languages.begin(), languages.end(), [](const TextLanguage& language) {
            return language.key == kPortugueseBrazilKey && language.translation == "pt-BR";
        });
    }
    case kEnglishAvailable: {
        const std::span<const TextLanguage> languages = TextLanguagesOf(&build);
        return std::count_if(languages.begin(), languages.end(),
                             [](const TextLanguage& language) { return language.key == kEnglishKey; }) == 1;
    }
    case kEnglishReady: {
        const std::span<const TextLanguage> languages = TextLanguagesOf(&build);
        return std::count_if(languages.begin(), languages.end(),
                             [](const TextLanguage& language) { return language.key == kEnglishKey; }) == 1;
    }
    case kEnglishPort:
        return OffersPortEnglish(&build);
    case kRussian: {
        const std::span<const TextLanguage> languages = TextLanguagesOf(&build);
        return std::any_of(languages.begin(), languages.end(), [](const TextLanguage& language) {
            return language.key == kRussianKey && language.translation == kPortRussian;
        });
    }
    default:
        return true;
    }
}

// The translation can start: the slot's sheets have an archive, a slot not in English its source map, a font without the
// letters its glyph probe, and the title menu's Exit Game row its text.
bool TranslationReady(const GameBuild& build) {
    const TranslationProfile* profile = build.translation;
    if (!profile || !profile->archive || !*profile->archive || PtBrTranslationFiles().empty()) return false;
    if (!profile->source.empty() && !PtBrSource(profile->source)) return false;
    if (!profile->visual_archive || !*profile->visual_archive || PtBrVisualPatches(profile->visuals).empty()) return false;
    if (profile->font_entry.empty() != (profile->font_probe == 0)) return false;
    return std::any_of(std::begin(exit_game_languages), std::end(exit_game_languages), [](const ExitGameLanguage& language) {
        return language.key == kPortugueseBrazilKey && *language.row && *language.help;
    });
}

// The built-in English corpus, the slot's PT-BR map and its English delta, and Exit Game's English row.
bool PortEnglishReady(const GameBuild& build) {
    const TranslationProfile* profile = build.translation;
    if (!profile || profile->source.empty() || EnglishTranslationFiles().size() != 13 || !EnglishSource("US") ||
        !PtBrSource(profile->source) || !EnglishSource(profile->source)) {
        return false;
    }
    const TextLanguage& english = ResolveTextLanguage(&build, kEnglishKey);
    const TextLanguage& portuguese = ResolveTextLanguage(&build, kPortugueseBrazilKey);
    return english.translation == dcp::kPortEnglish && english.suffix == portuguese.suffix &&
           english.ps4_id == portuguese.ps4_id &&
           std::any_of(std::begin(exit_game_languages), std::end(exit_game_languages),
                       [](const ExitGameLanguage& language) { return language.key == kEnglishKey; });
}

// The Russian corpus and letters, the slot's maps when it is not English, a main font for the letters, Russian in the
// same slot as Portuguese, and Exit Game's Russian row in both spellings.
bool RussianReady(const GameBuild& build) {
    const TranslationProfile* profile = build.translation;
    const TranslationFile* glyphs = RussianGlyphs();
    if (!profile || RussianTranslationFiles().size() != 13 || !glyphs || !ParseCyrillicGlyphs({glyphs->data, glyphs->size})) {
        return false;
    }
    if (!profile->source.empty() &&
        (!PtBrSource(profile->source) || !EnglishSource(profile->source) || !RussianSource(profile->source))) {
        return false;
    }
    if (profile->cyrillic.entry.empty() || !profile->cyrillic.probe || profile->cyrillic.cells == CYRILLIC_CELLS_NONE) return false;
    const TextLanguage& russian = ResolveTextLanguage(&build, kRussianKey);
    const TextLanguage& portuguese = ResolveTextLanguage(&build, kPortugueseBrazilKey);
    return russian.translation == kPortRussian && russian.suffix == portuguese.suffix && russian.ps4_id == portuguese.ps4_id &&
           std::any_of(std::begin(exit_game_languages), std::end(exit_game_languages),
                       [](const ExitGameLanguage& language) { return language.key == kRussianKey && language.kana_cyrillic; });
}

bool NativeEnglishSlot(const GameBuild& build) {
    return std::any_of(build.text_languages.begin(), build.text_languages.end(),
                       [](const TextLanguage& language) { return language.key == kEnglishKey && language.suffix == "US"; });
}

// Whether the loader has a way to install the feature for the build: a table for this exact image or a locator its
// profile asks for. The real images prove the locators in CheckFixtures, synthetic images in dcp-feature-sites-tests.
bool RuntimeImplements(const GameBuild& build, const DcpGameBuild& game, const Contract& row, Feature feature) {
    const bool known = game.title_id && *game.title_id && game.version && *game.version;
    switch (feature) {
    case kCheats:
        return known && runtime_cheats_hooks_wanted(game.cheats) && (IsUs100(build) || game.features_by_signature);
    case kOnlinePlay:
        return known && CapabilitiesOf(build).system_type != Mapping::kNone;
    case kTrueUltrawide:
        return known && game.true_ultrawide && (Listed(ultrawide_records, build) || game.features_by_signature);
    case kRenderResolution:
    case kAspectRatio:
        return known && (game.resolution_site_count == DCP_RENDER_SIZE_SIGNATURE_COUNT || game.resolution_by_signature) &&
               !(game.resolution_site_count && game.resolution_by_signature);
    case kStorySkip:
    case kTutorialSkip:
        return known && CapabilitiesOf(build).skip_offers != Mapping::kNone;
    case kSkipIntro:
        return known && CapabilitiesOf(build).skip_intro != Mapping::kNone;
    case kMenuButtons:
        return known && CapabilitiesOf(build).menu_buttons != Mapping::kNone;
    case kLzcnt:
        return known && CapabilitiesOf(build).lzcnt != Mapping::kNone;
    case kArachnophobia:
        return std::any_of(std::begin(kSharedGameFiles), std::end(kSharedGameFiles),
                           [](const char* file) { return std::string_view(file) == "DRACRO.CPK"; });
    case kSaveLoad:
        return known && CapabilitiesOf(build).startup_save == row.startup_save;
    case kXboxPrompts:
        return build.xbox_prompts;
    case kVoiceLanguage:
        return known && game.voice_language;
    case kExitGame:
        return known && game.exit_game;
    case kUnlockGallery:
        return known && game.unlock_gallery && CapabilitiesOf(build).unlock_gallery != Mapping::kNone;
    case kBossBattle:
        return known && CapabilitiesOf(build).boss_battle != Mapping::kNone;
    case kEndgameUnlocks:
        return known && CapabilitiesOf(build).endgame != Mapping::kNone;
    case kBrazilianPortuguese:
        return known && TranslationReady(build);
    case kEnglishAvailable:
    case kEnglishReady:
        return known && (NativeEnglishSlot(build) || PortEnglishReady(build));
    case kEnglishPort:
        return known && PortEnglishReady(build);
    case kRussian:
        return known && RussianReady(build);
    default:
        return known;
    }
}

// A GLOBAL feature passes only when the launcher offers it and the runtime implements it; Port English passes as NOT
// APPLICABLE only on a build with an English slot of its own.
bool FeaturePasses(const GameBuild& build, const DcpGameBuild& game, const Contract& row, Feature feature,
                   std::string* why) {
    const bool offered = LauncherOffers(build, feature);
    const bool implemented = RuntimeImplements(build, game, row, feature);
    const bool native = feature == kEnglishPort && NativeEnglish(row);
    const bool native_ok = NativeEnglishSlot(build);
    const bool pass = native ? !offered && !implemented && native_ok : offered && implemented;
    if (!pass && why) {
        *why = std::string(native ? "expected native, " : "expected on, ") + "launcher " + (offered ? "on" : "off") +
               ", runtime " + (implemented ? "on" : "off");
    }
    return pass;
}

struct FeatureTally {
    size_t passed = 0, native = 0;
    std::string failures;
};
FeatureTally g_tally[kFeatureCount];

void TestContract() {
    g_scope = "contract";
    CHECK(SupportedBuilds().size() == std::size(kContracts));
    for (const GameBuild& build : SupportedBuilds()) {
        const Contract* row = FindContract(build.label);
        CHECK(row != nullptr);
        if (!row) {
            std::printf("  %s has no parity contract row\n", build.label);
            continue;
        }
        g_scope = build.label;
        const Capabilities caps = CapabilitiesOf(build);
        CHECK(caps.startup_save == row->startup_save);
        CHECK(caps.languages == row->languages);
        CHECK(caps.translations ==
              (NativeEnglish(*row) ? "korean brazilian_portuguese russian" : "english brazilian_portuguese russian"));
        g_scope = "contract";
    }
    for (const Contract& row : kContracts) {
        CHECK(FindBuild(row.label) != nullptr);
    }
}

// Skip Intro is control flow in the executable: no selectable language of any build changes the setting, the mapping or
// what the loader is given.
void TestSkipIntroLanguages() {
    const fs::path dir = fs::temp_directory_path() / "dcp_build_parity_intro";
    fs::create_directories(dir);
    const std::string source = ReadText("src/skip_intro.c");
    CHECK(source.find("anguage") == std::string::npos && source.find("text_language") == std::string::npos);
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        const Capabilities caps = CapabilitiesOf(build);
        CHECK(caps.skip_intro != Mapping::kNone && !TextLanguagesOf(&build).empty());
        for (const TextLanguage& language : TextLanguagesOf(&build)) {
            const fs::path ini = dir / "dcp.ini";
            std::ofstream(ini, std::ios::trunc) << "text_language = " << language.key << "\nskip_intro = 1\n";
            CHECK(dcp_skip_intro(ini.string().c_str()) == 1);
            CHECK(CapabilitiesOf(build).skip_intro == caps.skip_intro);
            SkipIntroSites sites{};
            const unsigned char none[1] = {0};
            CHECK(skip_intro_locate(none, 0, Key(build).c_str(), &sites) == (caps.skip_intro == Mapping::kTable));
        }
    }
    fs::remove_all(dir);
}

// Unlock Gallery reads the save's art array in the executable: no selectable language of any build changes the setting,
// the mapping or what the loader is given.
void TestUnlockGalleryLanguages() {
    const fs::path dir = fs::temp_directory_path() / "dcp_build_parity_gallery";
    fs::create_directories(dir);
    const std::string source = ReadText("src/gallery_unlock.c");
    CHECK(source.find("anguage") == std::string::npos && source.find("text_language") == std::string::npos);
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        const Capabilities caps = CapabilitiesOf(build);
        CHECK(caps.unlock_gallery != Mapping::kNone && !TextLanguagesOf(&build).empty());
        for (const TextLanguage& language : TextLanguagesOf(&build)) {
            const fs::path ini = dir / "dcp.ini";
            std::ofstream(ini, std::ios::trunc) << "text_language = " << language.key << "\nunlock_gallery = 1\n";
            CHECK(dcp_unlock_gallery(ini.string().c_str()) == 1);
            CHECK(CapabilitiesOf(build).unlock_gallery == caps.unlock_gallery);
            uint64_t site = 0;
            const unsigned char none[1] = {0};
            CHECK(gallery_unlock_locate(none, 0, Key(build).c_str(), &site) == (caps.unlock_gallery == Mapping::kTable));
        }
    }
    fs::remove_all(dir);
}

// Japanese Menu Buttons is a flag in the executable: no selectable language of any build changes the setting, the
// mapping or what the loader is given.
void TestMenuButtonsLanguages() {
    const fs::path dir = fs::temp_directory_path() / "dcp_build_parity_buttons";
    fs::create_directories(dir);
    const std::string source = ReadText("src/menu_buttons.c");
    CHECK(source.find("anguage") == std::string::npos && source.find("text_language") == std::string::npos);
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        const Capabilities caps = CapabilitiesOf(build);
        CHECK(caps.menu_buttons != Mapping::kNone && !TextLanguagesOf(&build).empty());
        for (const TextLanguage& language : TextLanguagesOf(&build)) {
            const fs::path ini = dir / "dcp.ini";
            std::ofstream(ini, std::ios::trunc) << "text_language = " << language.key << "\njapanese_menu_buttons = 1\n";
            CHECK(dcp_japanese_menu_buttons(ini.string().c_str()) == 1);
            CHECK(CapabilitiesOf(build).menu_buttons == caps.menu_buttons);
            MenuButtonSites sites;
            const unsigned char none[1] = {0};
            CHECK(menu_buttons_locate(none, 0, Key(build).c_str(), &sites) == (caps.menu_buttons == Mapping::kTable));
            std::ofstream(ini, std::ios::trunc) << "text_language = " << language.key << "\n";
            CHECK(dcp_japanese_menu_buttons(ini.string().c_str()) == 0);
        }
    }
    fs::remove_all(dir);
}

// Every build against the reference feature set: launcher, runtime and contract must agree for each feature.
void TestGlobalFeatures() {
    runtime_cheats_set_online(0);
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        const Contract* row = FindContract(build.label);
        DcpGameBuild game{};
        CHECK(row && LoaderBuild(build, game) && SameView(game, LoaderView(build)));
        if (!row || !game.label) {
            continue;
        }
        for (size_t f = 0; f < kFeatureCount; ++f) {
            std::string why;
            const bool pass = FeaturePasses(build, game, *row, Feature(f), &why);
            CHECK(pass);
            if (pass) {
                ++g_tally[f].passed;
                g_tally[f].native += f == kEnglishPort && NativeEnglish(*row);
            } else {
                std::printf("  %s: %s %s\n", build.label, kFeatureNames[f], why.c_str());
                g_tally[f].failures += std::string(g_tally[f].failures.empty() ? "" : ", ") + build.label;
            }
        }
    }
}

// Every selectable language of every build has Exit Game text, the table holds no language no build can select, and a
// build that offers Exit Game has the languages its contract row lists.
void TestExitGameLanguages() {
    std::set<std::string> used;
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        const Contract* row = FindContract(build.label);
        CHECK(build.exit_game && row);
        std::string joined;
        for (const TextLanguage& language : TextLanguagesOf(&build)) {
            const ExitGameLanguage* text = nullptr;
            for (const ExitGameLanguage& candidate : exit_game_languages) {
                if (language.key == candidate.key) text = &candidate;
            }
            CHECK(text && text->row && *text->row && text->help && *text->help);
            used.insert(std::string(language.key));
            if (language.translation.empty()) joined += (joined.empty() ? "" : " ") + std::string(language.key);
        }
        CHECK(row && joined == row->languages);
    }
    g_scope = "contract";
    CHECK(used.size() == EXIT_GAME_LANGUAGE_COUNT);
}

// The case an earlier contract let through: "CUSA10209 1.00 Asia/Hong Kong PASS real" while the launcher said "Cheats
// are not available for CUSA10209 1.00 Asia/Hong Kong". A supported build with any GLOBAL feature switched off fails.
void TestDisabledFeatureCannotPass() {
    g_scope = "contract";
    for (const GameBuild& build : SupportedBuilds()) {
        const Contract* row = FindContract(build.label);
        if (!row) {
            continue;
        }
        const auto refuses = [&](GameBuild copy, Feature feature) {
            return !FeaturePasses(copy, LoaderView(copy), *row, feature, nullptr);
        };
        GameBuild copy = build;
        copy.cheats = false;
        CHECK(refuses(copy, kCheats));
        copy = build;
        copy.true_ultrawide = false;
        CHECK(refuses(copy, kTrueUltrawide));
        copy = build;
        copy.xbox_prompts = false;
        CHECK(refuses(copy, kXboxPrompts));
        copy = build;
        copy.resolution_sites = {};
        copy.resolution_by_signature = false;
        CHECK(refuses(copy, kRenderResolution) && refuses(copy, kAspectRatio));
        copy = build;
        copy.features_by_signature = false;
        CHECK(IsUs100(build) || refuses(copy, kCheats));
        copy = build;
        copy.voice_language = !build.voice_language;
        CHECK(refuses(copy, kVoiceLanguage));
        copy = build;
        copy.exit_game = false;
        CHECK(refuses(copy, kExitGame));
        copy = build;
        const TranslationProfile no_port_language = {build.text_languages, build.translation->archive, {}, {}, 0, build.translation->visual_archive, build.translation->visuals, {}};
        copy.translation = &no_port_language;
        CHECK(refuses(copy, kBrazilianPortuguese));
        TranslationProfile no_visuals = *build.translation;
        no_visuals.visual_archive = "";
        copy.translation = &no_visuals;
        CHECK(refuses(copy, kBrazilianPortuguese));
        TranslationProfile no_archive = *build.translation;
        no_archive.archive = "";
        copy.translation = &no_archive;
        CHECK(refuses(copy, kBrazilianPortuguese));
        TranslationProfile no_map = *build.translation;
        no_map.source = "NONE";
        copy.translation = &no_map;
        CHECK(refuses(copy, kBrazilianPortuguese));
        CHECK(NativeEnglish(*row) || refuses(copy, kEnglishPort));
        copy.translation = &no_port_language;
        CHECK(NativeEnglish(*row) || (refuses(copy, kEnglishPort) && refuses(copy, kEnglishAvailable) &&
                                      refuses(copy, kEnglishReady)));
        TranslationProfile no_probe = *build.translation;
        no_probe.font_entry = "other/fontUTF16.ftx";
        no_probe.font_probe = 0;
        copy.translation = &no_probe;
        CHECK(refuses(copy, kBrazilianPortuguese));
        copy.translation = &no_port_language;
        CHECK(refuses(copy, kRussian));
        TranslationProfile no_cyrillic = *build.translation;
        no_cyrillic.cyrillic = {};
        copy.translation = &no_cyrillic;
        CHECK(refuses(copy, kRussian));
        copy = build;
        copy.unlock_gallery = false;
        CHECK(refuses(copy, kUnlockGallery));
        copy = build;
        copy.boss_battle = false;
        CHECK(refuses(copy, kBossBattle));
        CHECK(CheatsAvailable(&build));
    }
    const GameBuild* hk = FindBuild("CUSA10209 1.00 Asia/Hong Kong");
    CHECK(hk && hk->cheats && CheatsAvailable(hk));

    const std::string launcher = ReadText("launcher/launcher.cpp");
    const std::string message = "Cheats are not available for ";
    const size_t at = launcher.find(message);
    CHECK(at != std::string::npos && launcher.find(message, at + 1) == std::string::npos);
    const size_t gate = launcher.rfind("const bool blocked = !CheatsAvailable(build_);", at);
    CHECK(gate != std::string::npos && at - gate < 200 && launcher.find("if (blocked)", gate) < at);
}

// An update offers everything its base offers, and the same languages.
void TestUpdateParity() {
    g_scope = "contract";
    for (const Chain& chain : kChains) {
        const GameBuild* update = FindBuild(chain.update);
        const GameBuild* base = FindBuild(chain.base);
        CHECK(update && base && BaseBuildOf(*update) == base);
        if (!update || !base) {
            continue;
        }
        g_scope = update->label;
        CHECK(std::string_view(base->title_id) == update->title_id && base->layers.size() == 1);
        const Capabilities b = CapabilitiesOf(*base), u = CapabilitiesOf(*update);
        const auto lost = [&](const char* feature, bool in_base, bool in_update) {
            if (in_base && !in_update) {
                std::printf("  %s lost %s of %s\n", update->label, feature, base->label);
            }
            CHECK(!in_base || in_update);
        };
        lost("cheats", b.cheats, u.cheats);
        lost("xbox prompts", b.xbox_prompts, u.xbox_prompts);
        lost("voice language", b.voice_language, u.voice_language);
        lost("true ultrawide", b.true_ultrawide, u.true_ultrawide);
        lost("render resolution and aspect ratio", b.custom_resolution, u.custom_resolution);
        lost("skip offers", b.skip_offers != Mapping::kNone, u.skip_offers != Mapping::kNone);
        lost("skip intro", b.skip_intro != Mapping::kNone, u.skip_intro != Mapping::kNone);
        lost("japanese menu buttons", b.menu_buttons != Mapping::kNone, u.menu_buttons != Mapping::kNone);
        lost("unlock gallery", b.unlock_gallery != Mapping::kNone, u.unlock_gallery != Mapping::kNone);
        lost("system type", b.system_type != Mapping::kNone, u.system_type != Mapping::kNone);
        lost("lzcnt rewrite", b.lzcnt != Mapping::kNone, u.lzcnt != Mapping::kNone);
        lost("startup save", b.startup_save != Mapping::kNone, u.startup_save != Mapping::kNone);
        lost("endgame unlocks", b.endgame != Mapping::kNone, u.endgame != Mapping::kNone);
        lost("boss battle", b.boss_battle != Mapping::kNone, u.boss_battle != Mapping::kNone);
        CHECK(u.languages == b.languages);
        CHECK(u.translations == b.translations);
        CHECK(update->features_by_signature && base->features_by_signature == !IsUs100(*base));
        CHECK(update->cheats == base->cheats && update->voice_language == base->voice_language &&
              update->true_ultrawide == base->true_ultrawide);
    }
    g_scope = "contract";
    // 1.02 and 1.03 are independent builds with the same contract.
    const GameBuild* jp102 = FindBuild("CUSA07001 1.02 Japan");
    const GameBuild* jp103 = FindBuild("CUSA07001 1.03 Japan");
    CHECK(jp102 && jp103 && std::string_view(jp102->eboot_sha256) != jp103->eboot_sha256);
    if (jp102 && jp103) {
        const Capabilities a = CapabilitiesOf(*jp102), c = CapabilitiesOf(*jp103);
        CHECK(a.cheats == c.cheats && a.true_ultrawide == c.true_ultrawide && a.resolution == c.resolution &&
              a.startup_save == c.startup_save && a.languages == c.languages);
        CHECK(jp102->resolution_sites.data() != jp103->resolution_sites.data());
    }
}

// Launcher and runtime must agree in both directions: nothing is offered without its mapping, and nothing mapped is hidden.
void TestGateConsistency() {
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        const Capabilities caps = CapabilitiesOf(build);
        const GuestImageId* image = ImageOf(build);
        CHECK(caps.custom_resolution == (caps.resolution != Mapping::kNone));
        // US 1.00 has the static cheat tables; every other build finds its sites by signature. Voice Language is
        // located on every build.
        CHECK(build.features_by_signature == !IsUs100(build));
        CHECK(caps.true_ultrawide == (Listed(ultrawide_records, build) || build.features_by_signature));
        CHECK(!Listed(ultrawide_records, build) || caps.true_ultrawide);
        CHECK(caps.cheats && (IsUs100(build) || build.features_by_signature));
        CHECK(caps.voice_language);
        const std::string_view title = build.title_id;
        CHECK(caps.startup_save == (title == "CUSA07001" || title == "CUSA10487" ? Mapping::kTable : Mapping::kNone));
        CHECK(caps.xbox_prompts);
        CHECK(!build.keep_base_languages || BaseBuildOf(build) != nullptr);
        CHECK(!Key(build).empty());
        for (const SystemTypeRecord& record : system_type_records) {
            CHECK(std::string_view(record.build) != build.label || (image && record.image.size == image->size && record.image.entry == image->entry));
        }
        for (const UltrawideRecord& record : ultrawide_records) {
            CHECK(std::string_view(record.build) != build.label || (image && record.image.size == image->size && record.image.entry == image->entry));
        }
        for (const StartupSaveRecord& record : startup_save_records) {
            CHECK(std::string_view(record.build) != build.label || (image && record.image.size == image->size && record.image.entry == image->entry));
        }
    }
    g_scope = "contract";
    std::set<std::string> keys;
    for (const GameBuild& build : SupportedBuilds()) {
        CHECK(keys.insert(Key(build)).second);
    }
    for (size_t i = 0; i < std::size(lzcnt_builds); ++i) {
        for (size_t j = i + 1; j < std::size(lzcnt_builds); ++j) {
            CHECK(lzcnt_builds[i].image.size != lzcnt_builds[j].image.size ||
                  lzcnt_builds[i].image.entry != lzcnt_builds[j].image.entry);
        }
    }

    // The launcher gates a feature by build only through these helpers; any other use of the active build is a new gate
    // the contract does not know.
    const std::string launcher = ReadText("launcher/launcher.cpp");
    const char* const allowed[] = {"RestrictedToNativeResolution(build_)", "TrueUltrawideAvailable(build_)",
                                   "VoiceLanguagesOffered(paths_.app0, build_)", "CheatsAvailable(build_)",
                                   "UnlockGalleryAvailable(build_)",       "BossBattleAvailable(build_)",
                                   "xbox_available_",                      "XboxPromptsAvailable",
                                   "build_->xbox_prompts",                 "InstalledTextLanguages(paths_.app0, build_)",
                                   "InstalledPromptStyle(paths_.app0, *build_", "PromptArchives(paths_.app0, *build_",
                                   "PlanSavedPatches(settings_, paths_.app0, *build_",
                                   "build_->label",                        "BuildMetadataText(*build_)",
                                   "InstalledGameName(files_, build_)",    "build_ = check.build",
                                   "const GameBuild* build_",              "|| !build_)",
                                   "build_(check.build)",                  "build = *build_",
                                   "const bool known = build_ && files_ == GameFileState::kValid;",
                                   "known ? build_->title_id : \"\"",
                                   "EditorGame{RootsOf(paths_), build_}",
                                   "LauncherDisplayLanguage(build_, LauncherLanguage())",
                                   "[this] { return build_; },",
                                   "ArtSourcesOf(paths_.app0, build_ ? build_->regional_archive : nullptr)"};
    std::map<std::string, int> seen;
    size_t line_start = 0, unknown = 0;
    const std::regex word("\\bbuild_\\b");
    while (line_start < launcher.size()) {
        size_t line_end = launcher.find('\n', line_start);
        if (line_end == std::string::npos) line_end = launcher.size();
        const std::string line = launcher.substr(line_start, line_end - line_start);
        line_start = line_end + 1;
        if (!std::regex_search(line, word)) continue;
        bool known = false;
        for (const char* pattern : allowed) {
            if (line.find(pattern) != std::string::npos) {
                known = true;
                ++seen[pattern];
            }
        }
        if (!known) {
            ++unknown;
            std::printf("  launcher.cpp gates on the active build outside the contract: %s\n", line.c_str());
        }
    }
    CHECK(unknown == 0);
    for (const char* required : {"RestrictedToNativeResolution(build_)", "TrueUltrawideAvailable(build_)",
                                 "VoiceLanguagesOffered(paths_.app0, build_)", "CheatsAvailable(build_)",
                                 "UnlockGalleryAvailable(build_)", "BossBattleAvailable(build_)", "xbox_available_"}) {
        CHECK(seen[required] > 0);
    }
}

// Table or signature, never empty, partial, copied from another build or shared.
void TestResolutionStrategy() {
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        const Capabilities caps = CapabilitiesOf(build);
        if (caps.resolution == Mapping::kTable) {
            CHECK(build.resolution_sites.size() == DCP_RENDER_SIZE_SIGNATURE_COUNT && !build.resolution_by_signature);
            std::set<uint32_t> offsets;
            for (const DcpResolutionSite& site : build.resolution_sites) {
                offsets.insert(site.offset);
                CHECK(site.opcode_length == 1 || site.opcode_length == 2);
            }
            CHECK(offsets.size() == build.resolution_sites.size());
            std::vector<DcpResolutionSite> ordered(build.resolution_sites.begin(), build.resolution_sites.end());
            std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
            for (size_t i = 1; i < ordered.size(); ++i) {
                CHECK(ordered[i].offset >= ordered[i - 1].offset + ordered[i - 1].opcode_length + 4u);
            }
            for (const GameBuild& other : SupportedBuilds()) {
                if (&other == &build || other.resolution_sites.empty()) continue;
                std::set<uint32_t> theirs;
                for (const DcpResolutionSite& site : other.resolution_sites) theirs.insert(site.offset);
                CHECK(theirs != offsets);
            }
        } else if (caps.resolution == Mapping::kSignature) {
            CHECK(build.resolution_sites.empty() && build.resolution_by_signature);
            CHECK(DCP_RENDER_SIZE_SIGNATURE_COUNT == 23);
        }
        CHECK(caps.true_ultrawide == (Listed(ultrawide_records, build) || build.features_by_signature));
    }
}

void PlantSite(std::vector<unsigned char>& image, uint64_t at, const DcpResolutionSignature& signature) {
    std::memcpy(&image[at + signature.lead], signature.opcode, signature.opcode_length);
    std::memcpy(&image[at + signature.lead + signature.opcode_length], &signature.value, sizeof(signature.value));
}

void PlantSignature(std::vector<unsigned char>& image, uint64_t at, const DcpResolutionSignature& signature) {
    for (unsigned k = 0; k < signature.length; ++k) {
        if (signature.compare[k]) image[at + k] = signature.pattern[k];
    }
    PlantSite(image, at, signature);
}

int MatchesIn(const std::vector<unsigned char>& image, const DcpResolutionSignature& signature) {
    DcpResolutionSite site;
    DcpResolutionSignatureResult result{};
    dcp_find_resolution_sites(image.data(), image.size(), &signature, 1, &site, &result);
    return result.matches;
}

// Some signatures are windows of others (one code region), so, as in a real image, the longest are planted first and a
// signature that already matches once is not planted again.
std::vector<unsigned char> SyntheticRenderImage() {
    std::vector<unsigned char> image(0x20000, 0);
    std::vector<size_t> order(DCP_RENDER_SIZE_SIGNATURE_COUNT);
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [](size_t a, size_t b) {
        return dcp_render_size_signatures[a].length > dcp_render_size_signatures[b].length;
    });
    uint64_t at = 0x1000;
    for (const size_t i : order) {
        if (MatchesIn(image, dcp_render_size_signatures[i]) == 1) continue;
        PlantSignature(image, at, dcp_render_size_signatures[i]);
        at += 0x400;
    }
    return image;
}

void TestSyntheticRenderLocator() {
    g_scope = "synthetic";
    std::vector<unsigned char> image = SyntheticRenderImage();
    DcpResolutionSite sites[DCP_RENDER_SIZE_SIGNATURE_COUNT];
    DcpResolutionSignatureResult results[DCP_RENDER_SIZE_SIGNATURE_COUNT];
    const auto find = [&](const std::vector<unsigned char>& bytes) {
        return dcp_find_resolution_sites(bytes.data(), bytes.size(), dcp_render_size_signatures,
                                         DCP_RENDER_SIZE_SIGNATURE_COUNT, sites, results);
    };
    CHECK(find(image) == 1);
    std::vector<DcpResolutionSignatureResult> good(results, results + DCP_RENDER_SIZE_SIGNATURE_COUNT);
    for (const DcpResolutionSignatureResult& result : good) {
        CHECK(result.matches == 1 && result.valid);
    }

    // A site missing, ambiguous or changed makes the whole set refuse.
    for (size_t i = 0; i < DCP_RENDER_SIZE_SIGNATURE_COUNT; i += 5) {
        const DcpResolutionSignature& signature = dcp_render_size_signatures[i];
        const uint64_t start = good[i].offset - signature.lead;
        std::vector<unsigned char> broken = image;
        const size_t first = size_t(std::find(signature.compare, signature.compare + signature.length, 1) - signature.compare);
        broken[start + first] ^= 0xff;
        CHECK(find(broken) == 0 && results[i].matches == 0);

        broken = image;
        PlantSignature(broken, 0x1f000, signature);
        CHECK(find(broken) == 0 && results[i].matches == 2);

        broken = image;
        broken[good[i].offset + signature.opcode_length] ^= 0x01;
        CHECK(find(broken) == 0 && !results[i].valid);
    }
    CHECK(find(std::vector<unsigned char>(0x400, 0)) == 0);
    CHECK(dcp_find_resolution_sites(image.data(), image.size(), dcp_render_size_signatures, 0, sites, results) == 0);
}

size_t CountLzcnt(const uint8_t* image, uint64_t size) {
    size_t count = 0;
    for (uint64_t i = 0; i + 3 < size; ++i) {
        if (image[i] != 0xf3) continue;
        const uint64_t at = (image[i + 1] & 0xf0) == 0x40 ? i + 2 : i + 1;
        count += at + 1 < size && image[at] == 0x0f && image[at + 1] == 0xbd;
    }
    return count;
}

// Synthetic LZCNT image: the shapes at spread offsets stand for a build without a table.
// The European build stands alone: no other build's tables reach it, its features resolve in its own image, and the
// one table it has is keyed to that image.
void TestEuropeBuild() {
    g_scope = "europe";
    const GameBuild* europe = FindBuild("CUSA10487 1.03 Europe");
    CHECK(europe != nullptr);
    if (!europe) return;
    CHECK(europe == &SupportedBuilds().back() && BaseBuildOf(*europe) == nullptr);
    CHECK(Key(*europe) == "CUSA10487-1.03" && std::string_view(europe->folder) == "CUSA10487-1.03");
    const Capabilities caps = CapabilitiesOf(*europe);
    CHECK(caps.cheats && caps.xbox_prompts && caps.voice_language && caps.true_ultrawide && caps.custom_resolution);
    CHECK(caps.resolution == Mapping::kSignature && caps.skip_offers == Mapping::kSignature &&
          caps.skip_intro == Mapping::kSignature && caps.menu_buttons == Mapping::kSignature &&
          caps.unlock_gallery == Mapping::kSignature && caps.system_type == Mapping::kSignature &&
          caps.lzcnt == Mapping::kSignature && caps.boss_battle == Mapping::kSignature && caps.startup_save == Mapping::kTable);
    CHECK(caps.languages == kWestern && caps.translations == "korean brazilian_portuguese russian");
    CHECK(europe->features_by_signature && europe->resolution_by_signature && europe->check_prompt_fit);
    CHECK(!Listed(ultrawide_records, *europe));

    const GuestImageId* image = ImageOf(*europe);
    CHECK(image && image->size == 0x11f8060 && image->entry == 0x54c6a0);
    CHECK(!IsUs100(*europe));
    const StartupSaveRecord& record = startup_save_records[STARTUP_SAVE_RECORD_COUNT - 1];
    CHECK(std::string_view(record.build) == europe->label);
    CHECK(record.step_offset == 0x4ddbb0 && record.save_offset == 0x81a20 && record.accept_offset == 0x8bb50);

    std::vector<uint8_t> memory(0x20000, 0x90), stubs(1 << 16);
    CHECK(lzcnt_compat_install(memory.data(), image->size, image->entry, stubs.data(), stubs.size(), nullptr) ==
          LZCNT_COMPAT_UNKNOWN_IMAGE);
    CHECK(!voice_hooks_install(memory.data(), image->size, image->entry, nullptr, stubs.data(), stubs.size()));
    char detail[200];
    CHECK(!ultrawide_hooks_install(memory.data(), image->size, image->entry, stubs.data(), stubs.size(), 1.3125, detail,
                                   sizeof(detail)));
}

void TestSyntheticLzcnt() {
    g_scope = "synthetic";
    const size_t size = 0x10000, stubs = lzcnt_compat_stub_bytes();
    std::vector<uint8_t> memory(size + stubs, 0);
    uint32_t planted[LZCNT_SITE_COUNT];
    for (size_t i = 0; i < LZCNT_SITE_COUNT; ++i) {
        planted[i] = uint32_t(0x400 + i * 0x80);
        std::memcpy(memory.data() + planted[i], lzcnt_shapes[i].bytes, lzcnt_shapes[i].length);
    }
    uint32_t located[LZCNT_SITE_COUNT];
    CHECK(lzcnt_compat_locate(memory.data(), size, located) == LZCNT_COMPAT_OK);
    CHECK(std::equal(std::begin(located), std::end(located), std::begin(planted)));
    CHECK(lzcnt_compat_apply(memory.data(), size, located, lzcnt_shapes, LZCNT_SITE_COUNT, memory.data() + size, stubs) ==
          LZCNT_COMPAT_OK);
    CHECK(CountLzcnt(memory.data(), size) == 0);

    std::vector<uint8_t> shifted(size + stubs, 0);
    for (size_t i = 0; i < LZCNT_SITE_COUNT; ++i)
        std::memcpy(shifted.data() + planted[i], lzcnt_shapes[i].bytes, lzcnt_shapes[i].length);
    const uint8_t extra[] = {0xf3, 0x48, 0x0f, 0xbd, 0xc0};
    std::memcpy(shifted.data() + 0x8000, extra, sizeof(extra));
    CHECK(lzcnt_compat_locate(shifted.data(), size, located) == LZCNT_COMPAT_UNKNOWN_IMAGE);
    std::memset(shifted.data() + 0x8000, 0, sizeof(extra));
    shifted[planted[0] + lzcnt_shapes[0].length - 1] ^= 0x01;
    CHECK(lzcnt_compat_locate(shifted.data(), size, located) == LZCNT_COMPAT_UNKNOWN_IMAGE);
}

void TestOnline() {
    g_scope = "contract";
    CHECK(net::kOnlineProtocolVersion >= 1 && net::online_compatible(net::kOnlineProtocolVersion));
    CHECK(!net::online_compatible(0) && std::string_view(net::kOnlineGame) == "DragonsCrownPro");
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        // No per-build allowlist: Online Play needs a build key and the System type hook's mapping, nothing else.
        CHECK(!Key(build).empty());
        CHECK(CapabilitiesOf(build).system_type != Mapping::kNone);

        runtime_cheats_set_online(1);
        runtime_cheats_start(~0u, 10, 4);
        CHECK(runtime_cheats_online_locked() == 1);
        CHECK(runtime_cheats_log_state(build.cheats) == RUNTIME_CHEATS_ONLINE_LOCKED);
        CHECK(runtime_cheats_hooks_wanted(build.cheats) == 0);
        runtime_cheats_set_online(0);
        runtime_cheats_start(~0u, 10, 4);
        CHECK(runtime_cheats_online_locked() == 0);
        CHECK(runtime_cheats_log_state(build.cheats) == (build.cheats ? RUNTIME_CHEATS_LISTED : RUNTIME_CHEATS_UNAVAILABLE));
        CHECK((runtime_cheats_hooks_wanted(build.cheats) != 0) == build.cheats);
    }
    runtime_cheats_set_online(0);
}

// The loader reaches every mapping only through a supported build; an unknown executable is diagnosed and never patched.
void TestUnknownBuilds() {
    g_scope = "unknown";
    const std::set<std::string> fixture_labels = {"CUSA10454 1.00 USA", "CUSA07001 1.00 Japan", "CUSA07001 1.02 Japan",
                                                  "CUSA07001 1.03 Japan", "CUSA10209 1.00 Asia/Hong Kong"};
    const auto labels = [](const auto& records) {
        std::set<std::string> out;
        for (const auto& record : records) out.insert(record.build);
        return out;
    };
    CHECK(labels(lzcnt_builds) == fixture_labels);
    CHECK(labels(system_type_records) == fixture_labels);
    CHECK(labels(ultrawide_records) == fixture_labels);
    for (const StartupSaveRecord& record : startup_save_records) {
        CHECK(std::string_view(record.build).starts_with("CUSA07001 ") || std::string_view(record.build).starts_with("CUSA10487 "));
    }

    std::vector<uint8_t> image(0x20000, 0x90);
    const std::vector<uint8_t> before = image;
    const uint64_t size = image.size(), entry = 0x1000;
    std::vector<uint8_t> stubs(1 << 16);
    CHECK(skip_offers_install(image.data(), size, nullptr, SKIP_OFFER_STORY | SKIP_OFFER_TUTORIAL) == 0);
    CHECK(skip_intro_install(image.data(), size, entry, nullptr, 1, stubs.data(), stubs.size()) == 0);
    {
        const std::vector<uint8_t> untouched = image;
        CHECK(gallery_unlock_install(image.data(), size, entry, nullptr, 1, stubs.data(), stubs.size()) == 0 &&
              gallery_unlock_install(image.data(), size, entry, "CUSA00000-1.00", 1, stubs.data(), stubs.size()) == 0 &&
              gallery_unlock_install(image.data(), size, entry, "CUSA00000-1.00", 0, stubs.data(), stubs.size()) == 0 &&
              image == untouched);
    }
    {
        const std::vector<uint8_t> untouched = image;
        CHECK(menu_buttons_install(image.data(), size, nullptr, 1) == 0 && menu_buttons_install(image.data(), size, nullptr, 0) == 0 &&
              image == untouched);
        CHECK(menu_buttons_install(image.data(), size, "CUSA00000-1.00", 1) == 0 &&
              menu_buttons_install(image.data(), size, "CUSA00000-1.00", 0) == 0 && image == untouched);
    }
    CHECK(!startup_save_hook_install(image.data(), size, entry, stubs.data(), stubs.size()));
    CHECK(!voice_hooks_install(image.data(), size, entry, nullptr, stubs.data(), stubs.size()));
    char detail[200];
    CHECK(!ultrawide_hooks_install(image.data(), size, entry, stubs.data(), stubs.size(), 1.3125, detail, sizeof(detail)));
    CHECK(lzcnt_compat_install(image.data(), size, entry, stubs.data(), stubs.size(), nullptr) == LZCNT_COMPAT_UNKNOWN_IMAGE);
    uint32_t offsets[LZCNT_SITE_COUNT];
    CHECK(lzcnt_compat_locate(image.data(), size, offsets) == LZCNT_COMPAT_UNKNOWN_IMAGE);
    SystemTypeRecord located;
    CHECK(!system_type_locate(image.data(), size, entry, &located));
    CHECK(guest_hooks_verify(image.data(), size, entry, &cheats::kSupportedImage, nullptr, 0, nullptr) == GUEST_HOOK_WRONG_IMAGE);
    const DcpExecRange whole{0, size};
    const DcpImageView unknown_view{image.data(), size, &whole, 1};
    DcpExitGameSites no_sites{};
    DcpLocateReport no_report{};
    char no_failure[200];
    CHECK(!dcp_locate_exit_game_sites(&unknown_view, &no_sites, &no_report) && no_report.failure[0]);
    CHECK(!dcp_resolve_exit_game(nullptr, &unknown_view, &no_sites, no_failure, sizeof(no_failure)));
    CHECK(!exit_game_hook_install_located(image.data(), size, entry, &no_sites, stubs.data(), stubs.size()));
    CHECK(image == before);

    // An image.json that names a supported hash with another version, title or hash is no supported build.
    const fs::path dir = fs::temp_directory_path() / "dcp_build_parity_unknown";
    for (const GameBuild& build : SupportedBuilds()) {
        const std::pair<const char*, const char*> mismatches[] = {
            {build.title_id, "01.99"},
            {"CUSA00000", FinishedLayer(build).app_ver},
            {build.title_id, std::string_view(FinishedLayer(build).app_ver) == "01.00" ? "01.01" : "01.00"}};
        for (const auto& [title, app_ver] : mismatches) {
            fs::create_directories(dir);
            std::ofstream(dir / "image.json") << "{\n  \"title_id\": \"" << title << "\",\n  \"eboot_sha256\": \""
                                              << build.eboot_sha256 << "\",\n  \"app_ver\": \"" << app_ver << "\"\n}";
            DcpGameBuild unknown{};
            CHECK(dcp_game_build(dir.string().c_str(), &unknown) == 0);
        }
        fs::remove_all(dir);
    }
    fs::create_directories(dir);
    std::ofstream(dir / "image.json") << "{\n  \"title_id\": \"CUSA10454\",\n  \"eboot_sha256\": \"" << std::string(64, '0')
                                      << "\",\n  \"app_ver\": \"01.02\"\n}";
    DcpGameBuild unknown{};
    CHECK(dcp_game_build(dir.string().c_str(), &unknown) == 0);
    fs::remove_all(dir);

    const std::string loader = ReadText("src/loader.c");
    for (const char* gate : {"if (!known_build) fail_running(\"render resolution and aspect ratio need a supported game build\");",
                             "status==LZCNT_COMPAT_UNKNOWN_IMAGE && known_build",
                             "if (known_build && runtime_online_active())",
                             "skip_offers_install(image,size,known_build ? build_key : NULL,",
                             "skip_intro_install(image,size,entry,known_build ? build_key : NULL,",
                             "gallery_unlock_install(image,size,entry,known_build && game_build.unlock_gallery ? build_key : NULL,",
                             "menu_buttons_install(image,size,known_build ? build_key : NULL,japanese_menu_buttons);",
                             "exit_game_set_accept_east(japanese_menu_buttons && menu_buttons_applied);",
                             "if (known_build) startup_save_hook_install(",
                             "if (known_build && game_build.voice_language && voice_language!=DCP_VOICE_DEFAULT) {",
                             "voice_located=dcp_resolve_voice_language(&game_build,&view,&voice_sites,",
                             "dcp_resolve_features(known_build ? &game_build : NULL,",
                             "runtime_cheats_hooks_wanted(known_build && game_build.cheats)",
                             "known_build && game_build.true_ultrawide",
                             "dcp_resolve_exit_game(&game_build,&view,&exit_game_sites,",
                             "if (known_build && game_build.exit_game) {",
                             "exit_game_set_handler(dcpgpu_request_close);"}) {
        const bool present = loader.find(gate) != std::string::npos;
        if (!present) {
            std::printf("  loader gate missing: %s\n", gate);
        }
        CHECK(present);
    }
}

void TestLauncherAgreesWithLoader() {
    const fs::path dir = fs::temp_directory_path() / "dcp_build_parity_gate";
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        fs::create_directories(dir);
        std::ofstream(dir / "image.json") << "{\n  \"title_id\": \"" << build.title_id << "\",\n  \"eboot_sha256\": \""
                                          << build.eboot_sha256 << "\",\n  \"app_ver\": \""
                                          << FinishedLayer(build).app_ver << "\"\n}";
        DcpGameBuild game{};
        CHECK(dcp_game_build(dir.string().c_str(), &game) == 1);
        CHECK(std::string_view(game.label) == build.label);
        CHECK(game.cheats == build.cheats && game.voice_language == build.voice_language);
        CHECK(game.true_ultrawide == build.true_ultrawide && game.resolution_by_signature == build.resolution_by_signature);
        CHECK(game.resolution_site_count == build.resolution_sites.size());
        CHECK(!RestrictedToNativeResolution(&build) == (game.resolution_site_count > 0 || game.resolution_by_signature));
        CHECK(!(game.resolution_site_count > 0 && game.resolution_by_signature));
        fs::remove_all(dir);
    }
}

struct BootImage {
    std::vector<uint8_t> bytes;
    uint64_t entry = 0;
    std::vector<std::pair<uint64_t, uint64_t>> relative; // target, image offset: the loader stores the loaded address
};

uint64_t Read64(std::ifstream& in) {
    uint8_t b[8] = {};
    in.read(reinterpret_cast<char*>(b), 8);
    uint64_t value = 0;
    for (int i = 7; i >= 0; --i) value = value << 8 | b[i];
    return value;
}

// The memory image inside boot.bin (layout written by launcher/boot_image.cpp, read as tests/isa_tests.c does).
// The launcher's image folder, then the research copy of a build the launcher has not prepared here.
fs::path ImageFolder(const GameBuild& build) {
    const fs::path normal = fs::path(DCP_SOURCE_DIR) / "build" / "image" / build.folder;
    const fs::path research = fs::path(DCP_SOURCE_DIR) / "build" / "research" / "image" / build.folder;
    return !fs::exists(normal / "boot.bin") && fs::exists(research / "boot.bin") ? research : normal;
}

bool LoadBootImage(const GameBuild& build, BootImage& out) {
    std::ifstream in(ImageFolder(build) / "boot.bin", std::ios::binary);
    char magic[8] = {};
    if (!in.read(magic, 8) || std::memcmp(magic, "DCPBOOT1", 8)) {
        return false;
    }
    const uint64_t size = Read64(in);
    out.entry = Read64(in);
    const uint64_t segments = Read64(in), relocs = Read64(in), names = Read64(in);
    Read64(in), Read64(in);
    for (int i = 0; i < 4; ++i) Read64(in);
    const uint64_t modules = Read64(in);
    in.seekg(std::streamoff(modules * 56), std::ios::cur);
    const uint64_t bindings = Read64(in);
    in.seekg(std::streamoff(bindings * 24 + segments * 24 + names * 128), std::ios::cur);
    out.relative.clear();
    for (uint64_t i = 0; i < relocs; ++i) {
        const uint64_t target = Read64(in), kind = Read64(in), value = Read64(in);
        Read64(in);
        if (kind == 0) out.relative.push_back({target, value});
    }
    out.bytes.resize(size);
    return size && in.read(reinterpret_cast<char*>(out.bytes.data()), std::streamsize(size)).good();
}

struct Patched {
    uint64_t begin, end;
    std::string what;
};

// Character Editor and Quick Chat sites as tests/save_editor_tests.cpp and tests/comms_tests.cpp pin them, by the build
// whose executable it is (ImageOwner).
struct NativeSitePin {
    const char* owner;
    uint64_t unit_atlas[2], select_atlas;
    uint32_t comms_show, comms_text_call;
};
const NativeSitePin kNativeSitePins[] = {
    {"CUSA10454 1.00 USA", {0x10899d, 0x2dfc8d}, 0x39f511, 0x2e8130, 0x2e8527},
    {"CUSA07001 1.00 Japan", {0x107f8d, 0x2df19d}, 0x39e991, 0x2e7640, 0x2e7a37},
    {"CUSA07001 1.02 Japan", {0x10826d, 0x2df56d}, 0x39edd1, 0x2e7a10, 0x2e7e07},
    {"CUSA07001 1.03 Japan", {0x1082bd, 0x2df5bd}, 0x39ee21, 0x2e7a60, 0x2e7e57},
    {"CUSA10209 1.00 Asia/Hong Kong", {0x10811d, 0x2df32d}, 0x39eb01, 0x2e77d0, 0x2e7bc7},
};

const NativeSitePin* PinOf(const GameBuild& owner) {
    for (const NativeSitePin& pin : kNativeSitePins) {
        if (std::string_view(pin.owner) == owner.label) return &pin;
    }
    return nullptr;
}

// Every byte of [0, size) a hook installation changed, as ranges.
void AddChangedRanges(const uint8_t* before, const uint8_t* after, uint64_t size, const std::string& what,
                      std::vector<Patched>& out) {
    for (uint64_t at = 0; at < size;) {
        if (before[at] == after[at]) {
            ++at;
            continue;
        }
        const uint64_t begin = at;
        while (at < size && before[at] != after[at]) ++at;
        out.push_back({begin, at, what});
    }
}

// Every range the loader may write in this build's image when every feature is on; `located` holds the sites the
// loader's locators found when the build's profile asks for them.
// The Voice Language sites the loader resolves for the build's own image, which it relocates first. Every route, the
// narrator's included, must resolve on a build with a real image.
bool VoiceSitesOf(const GameBuild& build, const BootImage& image, DcpVoiceSites& sites) {
    DcpGameBuild game{};
    if (!LoaderBuild(build, game)) return false;
    std::vector<uint8_t> loaded(image.bytes);
    for (const auto& [target, value] : image.relative) {
        const uint64_t address = uint64_t(uintptr_t(loaded.data())) + value;
        if (target + 8 <= loaded.size()) std::memcpy(&loaded[target], &address, 8);
    }
    const DcpExecRange executable{0, loaded.size()};
    const DcpImageView view{loaded.data(), loaded.size(), &executable, 1};
    char failure[192];
    sites = {};
    const bool found = dcp_resolve_voice_language(&game, &view, &sites, failure, sizeof(failure)) == 1;
    if (!found) std::printf("  %s: Voice Language: %s\n", build.label, failure);
    else if (sites.narrator_route != DCP_NARRATOR_ROUTE_OK)
        std::printf("  %s: Voice Language narrator: %s\n", build.label, sites.narrator_failure);
    else if (!sites.actor_voice_banks || !sites.camp_voice_cue)
        std::printf("  %s: DCP-EBJ9GG actor/cooking: %s\n", build.label, sites.party_failure);
    return found && sites.actor_voice_banks && sites.camp_voice_cue && sites.narrator_route == DCP_NARRATOR_ROUTE_OK &&
           !image.relative.empty();
}

// DCP-EBJ9GG: check the actual table the cooking actor indexes, including the direct call with mapper mode disabled.
void CheckCookingCueTable(const BootImage& image, uint32_t selector) {
    const auto& bytes = image.bytes;
    const auto disp = [&](uint64_t pos) {
        int32_t value = 0;
        std::memcpy(&value, &bytes[pos], 4);
        return value;
    };
    const int64_t call = selector + 29;
    CHECK(call + 5 <= int64_t(bytes.size()) && bytes[call] == 0xe8);
    if (call + 5 > int64_t(bytes.size()) || bytes[call] != 0xe8) return;
    const int64_t play = call + 5 + disp(call + 1);
    const uint8_t lookup[] = {0x48, 0x8d, 0x0d};
    const bool callable = play >= 0 && play + 19 <= int64_t(bytes.size()) && !std::memcmp(&bytes[play + 12], lookup, 3);
    CHECK(callable);
    if (!callable) return;
    const int64_t table = play + 19 + disp(play + 15);
    const bool has_cues = table >= 0 && table + 193 * 16 <= int64_t(bytes.size());
    CHECK(has_cues);
    if (!has_cues) return;
    for (int lang = 0; lang < 2; ++lang) {
        for (int family = 0; family < 6; ++family) {
            for (int reaction = 0; reaction < 4; ++reaction) {
                const uint32_t cue = uint32_t(disp(table + 16 * (145 + lang * 24 + family * 4 + reaction) + 8));
                CHECK(cue == 2900u + 10u * family + reaction + 100000u * lang);
            }
        }
    }
}

void TestVoiceImages() {
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        BootImage image;
        if (!LoadBootImage(build, image)) {
            std::printf("VOICE-REAL|%s|NO_FIXTURE\n", build.label);
            continue;
        }
        const int before = g_failures;
        DcpVoiceSites sites{};
        const bool found = VoiceSitesOf(build, image, sites);
        CHECK(found && sites.resource_release && sites.cue_result);
        if (found) {
            CheckCookingCueTable(image, sites.camp_voice_cue);
            const size_t size = image.bytes.size();
            const size_t stub_start = (size + 0xfff) & ~size_t(0xfff);
            const size_t room = voice_hooks_stub_bytes();
            std::vector<uint8_t> memory(stub_start + room);
            for (const int language : {DCP_VOICE_ENGLISH, DCP_VOICE_JAPANESE}) {
                std::memcpy(memory.data(), image.bytes.data(), size);
                voice_hooks_configure(language, DCP_VOICE_ALL_CATEGORIES);
                CHECK(voice_hooks_install(memory.data(), size, image.entry, &sites, memory.data() + stub_start, room));
                CHECK(voice_hooks_routed() == DCP_VOICE_ALL_CATEGORIES &&
                      memory[sites.actor_voice_banks] == 0xe9 && memory[sites.camp_voice_cue] == 0xe9);
            }
            voice_hooks_configure(DCP_VOICE_DEFAULT, 0);
        }
        const fs::path prepared = fs::path(DCP_SOURCE_DIR) / "game" / "prepared" / build.folder;
        if (fs::is_directory(prepared)) {
            for (const int language : {DCP_VOICE_ENGLISH, DCP_VOICE_JAPANESE})
                CHECK(VoiceLanguageCategories(prepared, language) == DCP_VOICE_ALL_CATEGORIES);
        }
        std::printf("VOICE-REAL|%s|%s\n", build.label, g_failures == before ? "PASS" : "FAIL");
    }
}

std::vector<Patched> PatchedRanges(const GameBuild& build, const BootImage& image, const DcpFeatureSites& located) {
    std::vector<Patched> out;
    const auto add = [&](uint64_t at, uint64_t length, std::string what) { out.push_back({at, at + length, std::move(what)}); };
    const uint64_t size = image.bytes.size();
    for (const DcpResolutionSite& site : build.resolution_sites) {
        add(site.offset, site.opcode_length + 4u, "render size");
    }
    uint64_t story = 0, tutorial = 0;
    skip_offers_locate(image.bytes.data(), size, Key(build).c_str(), &story, &tutorial);
    if (story) add(story, 47, "story skip window");
    if (tutorial) add(tutorial, 12, "tutorial skip window");
    SkipIntroSites intro{};
    skip_intro_locate(image.bytes.data(), size, Key(build).c_str(), &intro);
    if (intro.redirect) add(intro.redirect, SKIP_INTRO_REDIRECT_BYTES, "skip intro opening step");
    if (intro.title) add(intro.title, SKIP_INTRO_TITLE_CALL_BYTES, "skip intro title step");
    uint64_t notice = 0;
    if (skip_intro_locate_notice(image.bytes.data(), size, Key(build).c_str(), &notice) == SKIP_INTRO_NOTICE_FOUND) {
        add(notice, SKIP_INTRO_BYPASS_BYTES, "skip intro regional notice");
    }
    uint64_t gallery = 0;
    gallery_unlock_locate(image.bytes.data(), size, Key(build).c_str(), &gallery);
    if (gallery) add(gallery, 5, "gallery list getter call");
    MenuButtonSites buttons;
    menu_buttons_locate(image.bytes.data(), size, Key(build).c_str(), &buttons);
    for (int i = 0; i < buttons.write_count; ++i) add(buttons.writes[i], 1, "menu buttons flag");
    if (buttons.western_sites) {
        for (uint64_t at : buttons.compares) add(at, 1, "menu buttons compare");
        add(buttons.load, 6, "menu buttons load");
    }
    for (const SystemTypeRecord& record : system_type_records) {
        if (std::string_view(record.build) == build.label) {
            for (uint32_t site : record.sites) add(site, 5, "system type");
        }
    }
    for (const StartupSaveRecord& record : startup_save_records) {
        if (std::string_view(record.build) == build.label) add(record.step_offset, STARTUP_SAVE_SITE_LENGTH, "startup save");
    }
    for (const LzcntBuild& record : lzcnt_builds) {
        if (std::string_view(record.build) != build.label) continue;
        for (size_t i = 0; i < LZCNT_SITE_COUNT; ++i) add(record.offsets[i], lzcnt_shapes[i].length, "lzcnt");
    }
    {
        const size_t base = (size_t(size) + 0xfff) / 0x1000 * 0x1000;
        AppearanceSites appearance{};
        if (appearance_hooks_locate(image.bytes.data(), size, &appearance)) {
            std::vector<uint8_t> copy(base + appearance_hooks_stub_bytes(), 0);
            std::memcpy(copy.data(), image.bytes.data(), size);
            if (appearance_hooks_install(copy.data(), size, image.entry, &appearance, copy.data() + base, appearance_hooks_stub_bytes()))
                AddChangedRanges(image.bytes.data(), copy.data(), size, "character editor appearance hook", out);
            appearance_hooks_set_weapon_names(nullptr, nullptr);
        }
        CommsBridgeSites comms{};
        if (comms_bridge_locate(image.bytes.data(), size, &comms)) {
            std::vector<uint8_t> copy(base + comms_bridge_stub_bytes(), 0);
            std::memcpy(copy.data(), image.bytes.data(), size);
            if (comms_bridge_install(copy.data(), size, image.entry, &comms, copy.data() + base, comms_bridge_stub_bytes()))
                AddChangedRanges(image.bytes.data(), copy.data(), size, "quick chat text hook", out);
            comms_bridge_attach(nullptr, nullptr);
        }
    }
    {
        const DcpExecRange executable{0, size};
        const DcpImageView view{image.bytes.data(), size, &executable, 1};
        DcpExitGameSites exit_game{};
        DcpLocateReport report{};
        if (dcp_locate_exit_game_sites(&view, &exit_game, &report)) {
            add(exit_game.sheet_fill, 10, "exit game sheet");
            add(exit_game.row_widget, 5, "exit game row");
            add(exit_game.row_widget - EXIT_GAME_WIDGET_BLOCK_BACK, 5, "exit game widget block");
            add(exit_game.row_widget - 4, 1, "exit game list length");
            for (int item = 0; item < EXIT_GAME_LIST_ITEMS; ++item)
                add(exit_game.row_widget - EXIT_GAME_WIDGET_BLOCK_BACK + 64 + 15 * item + 1, 1, "exit game item");
            add(exit_game.help_limits[0] - 8, 6, "exit game help hook");
            add(exit_game.help_limits[1] - 8, 6, "exit game help hook");
            add(exit_game.help_limits[0], 1, "exit game help limit");
            add(exit_game.help_limits[1], 1, "exit game help limit");
            add(exit_game.part_table_loads[0], 7, "exit game part table load");
            add(exit_game.part_table_loads[1], 7, "exit game part table load");
            add(exit_game.menu_tick, 6, "exit game menu tick");
            add(exit_game.part_setter, 8, "exit game part setter");
            for (const uint32_t part : exit_game.transition_parts) add(part, 1, "exit game transition part");
        }
    }
    DcpVoiceSites voice{};
    if (build.voice_language && VoiceSitesOf(build, image, voice)) {
        for (const uint32_t call : voice.cue_calls) add(call, 5, "voice language cue call");
        add(voice.resource_acquire, VOICE_RES_ACQUIRE_SITE_LENGTH, "voice language bank pin");
        add(voice.narrator_bank_select, VOICE_NARRATOR_BANK_SITE_LENGTH, "voice language narrator bank");
        add(voice.narrator_cue_base, VOICE_NARRATOR_BASE_SITE_LENGTH, "voice language narrator cue");
        add(voice.narrator_cue_helper, VOICE_NARRATOR_HELPER_SITE_LENGTH, "voice language narrator preview cue");
        add(voice.actor_voice_banks, DCP_VOICE_ACTOR_BANK_LENGTH, "actor voice banks");
        add(voice.camp_voice_cue, DCP_VOICE_CAMP_CUE_LENGTH, "camp voice cue");
        if (voice.resource_release) add(voice.resource_release, DCP_VOICE_RESOURCE_RELEASE_LENGTH, "voice bank release");
        if (voice.cue_result) add(voice.cue_result, DCP_VOICE_CUE_RESULT_LENGTH, "voice cue lookup");
    }
    const auto add_ultrawide = [&](const UltrawideRecord& record, const uint32_t* loads) {
        GuestHook hooks[ULTRAWIDE_HOOK_COUNT];
        ultrawide_record_hooks(&record, hooks);
        for (const GuestHook& hook : hooks) add(hook.offset, hook.length, std::string("ultrawide ") + hook.name);
        for (size_t i = 0; i < DCP_ORTHO_LOADS; ++i) add(loads[i], 8, "pass ortho load");
    };
    if (build.features_by_signature) {
        if (located.ultrawide) {
            add_ultrawide(ultrawide_record_from_sites(&located.ultrawide_sites, size, image.entry), located.ultrawide_sites.ortho_loads);
        }
        if (build.cheats && located.cheats) {
            for (const GuestHook& hook : cheats::HooksAt(located.cheat_sites.hooks, image.bytes.data(), size)) {
                add(hook.offset, hook.length, std::string("cheat ") + hook.name);
            }
        }
        return out;
    }
    for (const UltrawideRecord& record : ultrawide_records) {
        if (std::string_view(record.build) != build.label) continue;
        uint32_t loads[DCP_ORTHO_LOADS];
        for (size_t i = 0; i < DCP_ORTHO_LOADS; ++i) loads[i] = uint32_t(dcp_pass_ortho_sites[i].offset);
        add_ultrawide(record, loads);
    }
    if (build.cheats) {
        for (const GuestHook& hook : cheats::Hooks()) add(hook.offset, hook.length, std::string("cheat ") + hook.name);
    }
    return out;
}

std::span<const uint8_t> AsBytes(const std::string& text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}

const char* SystemTypeText(const char*) {
    return "text";
}

struct NativeInstall {
    bool character_editor = false, quick_chat = false, online = false;
};

// The Character Editor's atlas hooks go in after every other patch, as the loader installs them; their sites must be
// the pinned ones of this executable.
bool InstallAppearance(const GameBuild& build, uint8_t* image_bytes, uint64_t size, uint64_t entry, uint8_t* stubs) {
    const int before = g_failures;
    AppearanceSites sites{};
    CHECK(appearance_hooks_locate(image_bytes, size, &sites) == 1);
    const NativeSitePin* pin = PinOf(ImageOwner(build, size, entry));
    CHECK(pin != nullptr);
    if (pin) {
        CHECK(sites.unit_atlas[0] == pin->unit_atlas[0] && sites.unit_atlas[1] == pin->unit_atlas[1] &&
              sites.select_atlas == pin->select_atlas);
    }
    CHECK(appearance_hooks_install(image_bytes, size, entry, &sites, stubs, appearance_hooks_stub_bytes()) == 1);
    CHECK(image_bytes[sites.select_atlas] == 0xe9 && image_bytes[sites.unit_atlas[0]] == 0xe9);
    appearance_hooks_set_weapon_names(nullptr, nullptr);
    return g_failures == before;
}

// Installs every feature the build has on a private copy of its image, in the loader's order and through the loader's
// path (tables for CUSA10454 1.00, the located sites otherwise). Each fingerprint must hold and no installed patch may
// meet another's bytes; a feature the build does not have must refuse.
NativeInstall InstallEverything(const GameBuild& build, const BootImage& image, const DcpFeatureSites& located) {
    NativeInstall result;
    const Capabilities caps = CapabilitiesOf(build);
    const uint64_t size = image.bytes.size(), entry = image.entry;
    const size_t page = 0x1000, base = (size_t(size) + page - 1) / page * page;
    const size_t cheat_stubs = cheats::Hooks().size() * guest_hook_stub_size();
    const size_t room = cheat_stubs + startup_save_hook_stub_bytes() + voice_hooks_stub_bytes() +
                        system_type_hook_stub_bytes() + ultrawide_hooks_stub_bytes() + lzcnt_compat_stub_bytes() +
                        exit_game_hook_stub_bytes() + skip_intro_stub_bytes() + gallery_unlock_stub_bytes() +
                        boss_battle_stub_bytes() + endgame_unlocks_stub_bytes() + kraken_fix_stub_bytes() +
                        touch_absolute_stub_bytes() + appearance_hooks_stub_bytes();
    std::vector<uint8_t> memory(base + room + page, 0);
    std::memcpy(memory.data(), image.bytes.data(), size);
    uint8_t* area = memory.data() + base;
    const auto take = [&](size_t bytes) {
        uint8_t* at = area;
        area += bytes;
        return at;
    };
    uint8_t* lzcnt_stubs = take(lzcnt_compat_stub_bytes());
    uint8_t* cheat_area = take(cheat_stubs);
    uint8_t* save_area = take(startup_save_hook_stub_bytes());
    uint8_t* voice_area = take(voice_hooks_stub_bytes());
    uint8_t* system_area = take(system_type_hook_stub_bytes());
    uint8_t* ultrawide_area = take(ultrawide_hooks_stub_bytes());
    uint8_t* exit_game_area = take(exit_game_hook_stub_bytes());
    uint8_t* intro_area = take(skip_intro_stub_bytes());
    uint8_t* gallery_area = take(gallery_unlock_stub_bytes());
    uint8_t* boss_battle_area = take(boss_battle_stub_bytes());
    uint8_t* endgame_area = take(endgame_unlocks_stub_bytes());
    uint8_t* kraken_area = take(kraken_fix_stub_bytes());
    uint8_t* touch_area = take(touch_absolute_stub_bytes());
    uint8_t* appearance_area = take(appearance_hooks_stub_bytes());
    uint8_t* image_bytes = memory.data();

    const char* name = nullptr;
    CHECK(lzcnt_compat_install(image_bytes, size, entry, lzcnt_stubs, lzcnt_compat_stub_bytes(), &name) == LZCNT_COMPAT_OK);
    CHECK(name && std::string_view(name) == ImageOwner(build, size, entry).label && CountLzcnt(image_bytes, size) == 0);

    const std::span<const GuestHook> cheat_hooks = cheats::Hooks();
    if (build.features_by_signature) {
        CHECK(caps.cheats && located.cheats);
        CHECK(runtime_cheat_hooks_install_located(image_bytes, size, entry, &located.cheat_sites, cheat_area, cheat_stubs) == 1);
        CHECK(runtime_cheats_available() == 1);
        runtime_cheats_set_available(0);
    } else if (caps.cheats) {
        size_t installed = 0;
        for (size_t i = 0; i < cheat_hooks.size(); ++i) {
            size_t bad = 0;
            installed += guest_hooks_install(image_bytes, size, entry, &cheats::kSupportedImage, &cheat_hooks[i], 1,
                                             cheat_area + i * guest_hook_stub_size(), guest_hook_stub_size(), &bad) == GUEST_HOOK_OK;
        }
        CHECK(installed == cheat_hooks.size());
    } else {
        CHECK(guest_hooks_verify(image_bytes, size, entry, &cheats::kSupportedImage, cheat_hooks.data(), cheat_hooks.size(), nullptr) !=
              GUEST_HOOK_OK);
    }

    CHECK((startup_save_hook_install(image_bytes, size, entry, save_area, startup_save_hook_stub_bytes()) != 0) ==
          (caps.startup_save != Mapping::kNone));
    DcpVoiceSites voice{};
    CHECK(VoiceSitesOf(build, image, voice) == caps.voice_language);
    CHECK(!caps.voice_language || voice_hooks_install(image_bytes, size, entry, &voice, voice_area, voice_hooks_stub_bytes()) == 1);
    CHECK(system_type_hook_install(image_bytes, size, entry, system_area, system_type_hook_stub_bytes(), SystemTypeText) == 1);
    CHECK(skip_offers_install(image_bytes, size, Key(build).c_str(), SKIP_OFFER_STORY | SKIP_OFFER_TUTORIAL) ==
          (SKIP_OFFER_STORY | SKIP_OFFER_TUTORIAL));
    CHECK(skip_intro_install(image_bytes, size, entry, Key(build).c_str(), 0, intro_area, skip_intro_stub_bytes()) == 0);
    uint64_t notice_site = 0;
    CHECK(skip_intro_locate_notice(image.bytes.data(), size, Key(build).c_str(), &notice_site) != SKIP_INTRO_NOTICE_UNMATCHED);
    CHECK(skip_intro_install(image_bytes, size, entry, Key(build).c_str(), 1, intro_area, skip_intro_stub_bytes()) == 1);
    CHECK(skip_intro_claim() == 1 && skip_intro_claim() == 0);
    CHECK(notice_site == 0 || std::memcmp(image_bytes + notice_site, image.bytes.data() + notice_site, SKIP_INTRO_BYPASS_BYTES) != 0);
    CHECK(gallery_unlock_install(image_bytes, size, entry, Key(build).c_str(), 0, gallery_area, gallery_unlock_stub_bytes()) == 0);
    CHECK(gallery_unlock_install(image_bytes, size, entry, Key(build).c_str(), 1, gallery_area, gallery_unlock_stub_bytes()) == 1);
    {
        MenuButtonSites buttons;
        CHECK(menu_buttons_locate(image_bytes, size, Key(build).c_str(), &buttons) == 1 && buttons.reader);
        CHECK(buttons.western_sites);
        CHECK(menu_buttons_install(image_bytes, size, Key(build).c_str(), 0) == 1);
        for (int i = 0; i < buttons.write_count; ++i) CHECK(image_bytes[buttons.writes[i]] == 1);
        for (int i = 0; i < MENU_BUTTONS_COMPARES; ++i) CHECK(image_bytes[buttons.compares[i]] == (buttons.write_count ? 0 : 0xff));
        std::vector<uint8_t> japanese(image.bytes);
        CHECK(menu_buttons_install(japanese.data(), size, Key(build).c_str(), 1) == 1);
        for (int i = 0; i < buttons.write_count; ++i) CHECK(japanese[buttons.writes[i]] == 0);
        for (int i = 0; i < MENU_BUTTONS_COMPARES; ++i) CHECK(japanese[buttons.compares[i]] == 0);
    }

    {
        const DcpExecRange executable{0, size};
        const DcpImageView original{image.bytes.data(), size, &executable, 1};
        DcpExitGameSites sites{};
        char failure[200];
        const DcpGameBuild game = LoaderView(build);
        CHECK(dcp_resolve_exit_game(&game, &original, &sites, failure, sizeof(failure)) == 1);
        CHECK(exit_game_hook_install_located(image_bytes, size, entry, &sites, exit_game_area, exit_game_hook_stub_bytes()) == 1);
        CHECK(image_bytes[sites.help_limits[0]] == 6 && image_bytes[sites.help_limits[1]] == 6);
        {
            // four rows: the fifth widget is jumped over, the items follow the row order, the list is cut to four
            const uint8_t* block = image_bytes + sites.row_widget - EXIT_GAME_WIDGET_BLOCK_BACK;
            const uint8_t row_items[EXIT_GAME_LIST_ITEMS] = {0x7e, 0x81, 0x82, 0x84, 0x7f, 0x80};
            CHECK(block[0] == 0xe9 && block[1] == 59 && !block[2] && !block[3] && !block[4]);
            for (int item = 0; item < EXIT_GAME_LIST_ITEMS; ++item) CHECK(block[64 + 15 * item + 1] == row_items[item]);
            CHECK(image_bytes[sites.row_widget - 4] == EXIT_GAME_MENU_ITEMS);
            int32_t displacement, table_at;
            std::memcpy(&displacement, image_bytes + sites.menu_tick + 18, sizeof(displacement));
            table_at = int32_t(sites.menu_tick) + 22 + displacement;
            int32_t jump[7];
            std::memcpy(jump, image_bytes + table_at, sizeof(jump));
            for (int row = 0; row < 3; ++row) {
                // the result of row r runs the state-machine case of its action: Start 2, Options 5, Gallery 6
                const int32_t target = table_at + jump[2 + row];
                CHECK(image_bytes[target + 9] == (row == 0 ? 2 : row == 1 ? 5 : 6));
            }
            CHECK(jump[5] == jump[1] && jump[6] == jump[1]);
            int32_t part_load;
            std::memcpy(&part_load, image_bytes + sites.part_table_loads[0] + 3, sizeof(part_load));
            const int32_t part_table = int32_t(sites.part_table_loads[0]) + 7 + part_load;
            int32_t parts[9];
            std::memcpy(parts, image_bytes + part_table, sizeof(parts));
            CHECK(parts[3] == 13 && parts[4] == 97 && parts[5] == 134 && parts[6] == 166);
        }
        DcpGameBuild off = game;
        off.exit_game = 0;
        CHECK(dcp_resolve_exit_game(&off, &original, &sites, failure, sizeof(failure)) == 0);
    }

    const DcpResolution target = dcp_render_target(&dcp_resolutions[5], &dcp_aspect_ratios[0]);
    char error[320];
    DcpResolutionSite found[DCP_RENDER_SIZE_SIGNATURE_COUNT];
    DcpResolutionSignatureResult results[DCP_RENDER_SIZE_SIGNATURE_COUNT];
    const DcpResolutionSite* sites = build.resolution_sites.data();
    size_t site_count = build.resolution_sites.size();
    if (site_count == 0) {
        CHECK(dcp_find_resolution_sites(image_bytes, size, dcp_render_size_signatures, DCP_RENDER_SIZE_SIGNATURE_COUNT, found, results) == 1);
        sites = found;
        site_count = DCP_RENDER_SIZE_SIGNATURE_COUNT;
    }
    CHECK(dcp_apply_resolution(image_bytes, size, sites, site_count, &target, error, sizeof(error)) == 1);

    char detail[720] = {};
    if (build.features_by_signature) {
        CHECK(caps.true_ultrawide && located.ultrawide);
        CHECK(ultrawide_hooks_install_located(image_bytes, size, entry, &located.ultrawide_sites, ultrawide_area,
                                              ultrawide_hooks_stub_bytes(), 1.3125, detail, sizeof(detail)) == 1);
        DcpOrthoSite loads[DCP_ORTHO_LOADS];
        for (size_t i = 0; i < DCP_ORTHO_LOADS; ++i) {
            loads[i].offset = located.ultrawide_sites.ortho_loads[i];
            loads[i].value = dcp_pass_ortho_sites[i].value;
        }
        CHECK(dcp_apply_true_ultrawide(image_bytes, size, base + room, loads, DCP_ORTHO_LOADS, 1.3125, error, sizeof(error)) == 1);
    } else {
        const int ultrawide = ultrawide_hooks_install(image_bytes, size, entry, ultrawide_area, ultrawide_hooks_stub_bytes(),
                                                      1.3125, detail, sizeof(detail));
        CHECK(ultrawide == (caps.true_ultrawide ? 1 : 0));
        CHECK(!caps.true_ultrawide ||
              dcp_apply_true_ultrawide(image_bytes, size, base + room, dcp_pass_ortho_sites, DCP_PASS_ORTHO_SITE_COUNT, 1.3125,
                                       error, sizeof(error)) == 1);
    }
    CHECK(std::string_view(detail).find("off (") == std::string_view::npos);

    // Boss Battle and the endgame unlocks go in last, as the loader installs them, over everything above.
    {
        const DcpExecRange executable{0, size};
        const DcpImageView original{image.bytes.data(), size, &executable, 1};
        DcpEarlyStorySites town{};
        char failure[200];
        const DcpGameBuild game = LoaderView(build);
        const bool town_found = dcp_resolve_early_story(&game, &original, &town, failure, sizeof(failure)) == 1;
        CHECK(town_found);
        std::vector<uint8_t> searched(memory);
        CHECK(boss_battle_install(image_bytes, size, entry, Key(build).c_str(), 0, town_found ? &town : nullptr,
                                  boss_battle_area, boss_battle_stub_bytes()) == 1);
        // The searched installation is the table's, byte for byte, over the same patched image.
        CHECK(boss_battle_install(searched.data(), size, entry, "CUSA10209-1.02", 0, town_found ? &town : nullptr,
                                  searched.data() + (boss_battle_area - image_bytes), boss_battle_stub_bytes()) == 1);
        CHECK(std::equal(image_bytes, image_bytes + size, searched.begin()));
        CHECK(boss_battle_startable_count() == BOSS_BATTLE_ENCOUNTERS);
        boss_battle_set_available(0);
        const unsigned both = ENDGAME_UNLOCK_LABYRINTH | ENDGAME_UNLOCK_ULTIMATE_TOWER;
        CHECK(endgame_unlocks_install(image_bytes, size, entry, Key(build).c_str(), both, endgame_area,
                                      endgame_unlocks_stub_bytes()) == both);
        endgame_unlocks_set(0);
        uint64_t kraken_site = 0;
        CHECK(kraken_fix_locate(image.bytes.data(), size, Key(build).c_str(), &kraken_site) == 1 && kraken_site != 0);
        CHECK(kraken_fix_install(image_bytes, size, entry, Key(build).c_str(), kraken_area, kraken_fix_stub_bytes()) == 1);
        CHECK(kraken_site != 0 && image_bytes[kraken_site] == 0xe9);
        TouchAbsoluteSites touch_sites{};
        CHECK(touch_absolute_locate(image.bytes.data(), size, &touch_sites) == 1 && touch_sites.sites[0] != 0);
        CHECK(touch_absolute_install(image_bytes, size, entry, Key(build).c_str(), touch_area, touch_absolute_stub_bytes()) == 1);
        CHECK(image_bytes[touch_sites.sites[0]] == 0xe9 && image_bytes[touch_sites.sites[1]] == 0xe9);
    }
    const bool offline_appearance = InstallAppearance(build, image_bytes, size, entry, appearance_area);

    // Online Play as the loader patches it: no cheats, the party observer on the player tick, the Character Editor's
    // hooks, then the Quick Chat balloon bridge, which needs the party observer's unit tick.
    {
        const int before = g_failures;
        const size_t online_room = system_type_hook_stub_bytes() + party_hook_stub_bytes() + appearance_hooks_stub_bytes() +
                                   comms_bridge_stub_bytes();
        std::vector<uint8_t> online(base + online_room + page, 0);
        std::memcpy(online.data(), image.bytes.data(), size);
        uint8_t* stubs = online.data() + base;
        const DcpExecRange executable{0, size};
        const DcpImageView original{image.bytes.data(), size, &executable, 1};
        const DcpGameBuild game = LoaderView(build);
        CHECK(system_type_hook_install(online.data(), size, entry, stubs, system_type_hook_stub_bytes(), SystemTypeText) == 1);
        stubs += system_type_hook_stub_bytes();
        DcpPartySites party{};
        char failure[192];
        const bool party_found = dcp_resolve_party(&game, &original, &party, failure, sizeof(failure)) == 1;
        if (!party_found) std::printf("  %s: party tick: %s\n", build.label, failure);
        CHECK(party_found);
        CHECK(party_found && party_hook_install_located(online.data(), size, entry, &party, stubs, party_hook_stub_bytes()) == 1);
        stubs += party_hook_stub_bytes();
        result.online = g_failures == before;
        result.character_editor = InstallAppearance(build, online.data(), size, entry, stubs) && offline_appearance;
        stubs += appearance_hooks_stub_bytes();

        const int comms_before = g_failures;
        CommsBridgeSites comms{};
        CHECK(comms_bridge_locate(online.data(), size, &comms) == 1);
        const NativeSitePin* pin = PinOf(ImageOwner(build, size, entry));
        CHECK(pin && comms.show == pin->comms_show && comms.text_call == pin->comms_text_call);
        CHECK(comms_bridge_install(online.data(), size, entry, &comms, stubs, comms_bridge_stub_bytes()) == 1);
        CHECK(comms_bridge_active() == 1 && online[comms.text_call] == 0xe9 && online[party.tick] == 0xe9);
        comms_bridge_attach(nullptr, nullptr);
        party_hook_clear_unit_listeners();
        TouchAbsoluteSites offline_touch{}, online_touch{};
        CHECK(touch_absolute_locate(image.bytes.data(), size, &offline_touch) == 1);
        CHECK(touch_absolute_locate(online.data(), size, &online_touch) == 1);
        CHECK(online_touch.sites[0] == offline_touch.sites[0] && online_touch.sites[1] == offline_touch.sites[1]);
        result.quick_chat = party_found && g_failures == comms_before;
    }

    // Online Play: the Early Story hooks go in first and own the director's Start check; Boss Battle goes in beside them.
    {
        const DcpExecRange executable{0, size};
        const DcpImageView original{image.bytes.data(), size, &executable, 1};
        DcpEarlyStorySites town{};
        char failure[200];
        const DcpGameBuild game = LoaderView(build);
        CHECK(dcp_resolve_early_story(&game, &original, &town, failure, sizeof(failure)) == 1);
        const size_t story_stubs = early_story_online_stub_bytes();
        std::vector<uint8_t> online(base + story_stubs + boss_battle_stub_bytes() + page, 0);
        std::memcpy(online.data(), image.bytes.data(), size);
        CHECK(early_story_online_install(online.data(), size, entry, &town, online.data() + base, story_stubs) == 1);
        std::vector<uint8_t> searched(online);
        CHECK(boss_battle_install(searched.data(), size, entry, "CUSA10487-1.03", 1, &town, searched.data() + base + story_stubs,
                                  boss_battle_stub_bytes()) == 1);
        CHECK(boss_battle_install(online.data(), size, entry, Key(build).c_str(), 1, &town, online.data() + base + story_stubs,
                                  boss_battle_stub_bytes()) == 1);
        CHECK(std::equal(online.begin(), online.begin() + std::ptrdiff_t(size), searched.begin()));
        CHECK(boss_battle_online_available() && online[town.menu_step_call] == 0xe9 && online[town.room_wish_location] == 0xe9);
        const uint64_t create = network_menu_create_function(image.bytes.data(), size, town.menu_kind_store);
        CHECK(create != 0 && create < size && town.menu_kind_store - town.menu_press_call < 0x400 && network_menu_request_available());
        for (const uint64_t mutated : {uint64_t(town.menu_kind_store) - 0x86, uint64_t(town.menu_kind_store) - 0x7a, create + 0xb}) {
            std::vector<uint8_t> copy(image.bytes.begin(), image.bytes.begin() + std::ptrdiff_t(size));
            copy[mutated] ^= 0x01;
            CHECK(network_menu_create_function(copy.data(), size, town.menu_kind_store) == 0);
        }
        network_menu_set_create(nullptr);
        boss_battle_set_available(0);
        boss_battle_online_set_available(0);
        network_access_set(NETWORK_ACCESS_BOSS_BATTLE, nullptr);
        network_access_set_installed(0);
        early_story_set_active(0);
        hydeland_town_set_installed(0);
    }

    // Near misses: the same bytes with another entry or size are no supported image to any mapping.
    std::vector<uint8_t> near(memory.begin(), memory.begin() + std::ptrdiff_t(base + room + page));
    std::memcpy(near.data(), image.bytes.data(), size);
    for (const uint64_t other_entry : {entry + 0x10, entry ^ 0x1000}) {
        CHECK(lzcnt_compat_install(near.data(), size, other_entry, near.data() + base, room, nullptr) == LZCNT_COMPAT_UNKNOWN_IMAGE);
        CHECK(!startup_save_hook_install(near.data(), size, other_entry, near.data() + base, room));
        CHECK(!voice_hooks_install(near.data(), size, other_entry, nullptr, near.data() + base, room));
        CHECK(!ultrawide_hooks_install(near.data(), size, other_entry, near.data() + base, room, 1.3125, detail, sizeof(detail)));
        CHECK(guest_hooks_verify(near.data(), size, other_entry, &cheats::kSupportedImage, nullptr, 0, nullptr) != GUEST_HOOK_OK);
    }
    CHECK(!ultrawide_hooks_install(near.data(), size - 0x10, entry, near.data() + base, room, 1.3125, detail, sizeof(detail)));
    CHECK(std::equal(near.begin(), near.begin() + std::ptrdiff_t(size), image.bytes.begin()));
    return result;
}

struct FixtureReport {
    bool executable = false;
    bool prepared = false;
    bool image_identity = false;
    std::string note;
    bool patches = false;
    NativeInstall native;
};

// What stands behind a feature on a build, beyond the automated contract that every build has to pass.
// kStatic: proven on fixtures and the port's own data; its run on the build's game data is not.
enum class Proof { kNotNeeded, kRealExecutable, kReporterLog, kContract, kStatic, kUncovered };

parity::ContractResult g_contract;

// The contract features that run a native feature's code; empty for one that patches archives or text.
std::vector<std::string> ContractOf(Feature feature) {
    switch (feature) {
    case kCheats: return {"Cheats"};
    case kOnlinePlay: return {"Online System type", "Party hooks", "Early Story Online", "Quick Chat"};
    case kTrueUltrawide: return {"True Ultrawide"};
    case kRenderResolution:
    case kAspectRatio: return {"Render resolution and 4K"};
    case kStorySkip: return {"Story Skip Offer"};
    case kTutorialSkip: return {"Tutorial Skip Offer"};
    case kSkipIntro: return {"Skip Intro"};
    case kMenuButtons: return {"Menu Buttons (Western)", "Menu Buttons (Japanese)"};
    case kLzcnt: return {"LZCNT compatibility"};
    case kSaveLoad: return {"Startup save"};
    case kVoiceLanguage: return {"Voice Language"};
    case kExitGame: return {"Exit Game"};
    case kUnlockGallery: return {"Unlock Gallery"};
    case kBossBattle: return {"Boss Battle", "Boss Battle Online"};
    case kEndgameUnlocks: return {"Endgame unlocks"};
    default: return {};
    }
}

// What a reporter's read-only scan of the real CUSA10487 1.03 executable proved; tests/feature_sites_tests.cpp pins the
// sites. The scan had no Skip Intro, Unlock Gallery or Japanese Menu Buttons signatures, and its signatures for the Skip
// offers, Exit Game, Online Play and the startup save do not cover what those features check when they install.
constexpr Feature kEuropeScanned[] = {kCheats, kTrueUltrawide, kRenderResolution, kAspectRatio, kLzcnt};

// What the issue #14 log of the CUSA10209 1.02 executable proved: the scan's render size and LZCNT sites, the loader's own
// locators and searches on that image, and the hooks its v1.5.0 session installed. Boss Battle, the endgame unlocks, the
// Skip offers and Online Play were not in it.
constexpr Feature kAsia102Logged[] = {kCheats, kTrueUltrawide, kRenderResolution, kAspectRatio, kLzcnt, kSkipIntro,
                                      kMenuButtons, kUnlockGallery, kVoiceLanguage, kExitGame};

template <size_t N>
bool Holds(const Feature (&features)[N], Feature feature) {
    return std::find(std::begin(features), std::end(features), feature) != std::end(features);
}

bool InReporterLog(const GameBuild& build, Feature feature) {
    const std::string key = Key(build);
    return (key == "CUSA10487-1.03" && Holds(kEuropeScanned, feature)) || (key == "CUSA10209-1.02" && Holds(kAsia102Logged, feature));
}

Proof ProofOf(const GameBuild& build, const Contract& row, Feature feature, const FixtureReport& report) {
    switch (feature) {
    case kController:
    case kKeyboard:
    case kGraphics:
        return Proof::kNotNeeded;
    case kArachnophobia:
    case kXboxPrompts:
    case kBrazilianPortuguese:
    case kEnglishAvailable:
    case kEnglishReady:
    case kRussian:
        return report.prepared ? Proof::kRealExecutable : Proof::kStatic;
    case kEnglishPort:
        if (NativeEnglish(row)) return Proof::kNotNeeded;
        return report.prepared ? Proof::kRealExecutable : Proof::kStatic;
    case kSaveLoad:
        if (row.startup_save == Mapping::kNone) return Proof::kNotNeeded;
        break;
    default:
        break;
    }
    const std::vector<std::string> covered = ContractOf(feature);
    if (covered.empty() || !std::all_of(covered.begin(), covered.end(), [](const std::string& name) { return g_contract.Covers(name); }))
        return Proof::kUncovered;
    if (report.executable) return Proof::kRealExecutable;
    return InReporterLog(build, feature) ? Proof::kReporterLog : Proof::kContract;
}

// Every feature of every build stands on the contract or on fixtures; a real executable or a log only adds to it.
void TestProofNeedsEvidence() {
    g_scope = "contract";
    const FixtureReport none, real{true, true, true, "", false, {}};
    for (const GameBuild& build : SupportedBuilds()) {
        const Contract* row = FindContract(build.label);
        if (!row) continue;
        for (size_t f = 0; f < kFeatureCount; ++f) {
            const Feature feature = Feature(f);
            const Proof without = ProofOf(build, *row, feature, none), with = ProofOf(build, *row, feature, real);
            CHECK(without != Proof::kUncovered && with != Proof::kUncovered && without != Proof::kRealExecutable);
            CHECK(with == Proof::kRealExecutable || with == Proof::kNotNeeded);
            CHECK((without == Proof::kReporterLog) == (InReporterLog(build, feature) && !ContractOf(feature).empty()));
            CHECK(ContractOf(feature).empty() || without == Proof::kNotNeeded || without == Proof::kReporterLog || without == Proof::kContract);
        }
    }
}

// Port English on a real game: the built-in corpus served over the slot, with no installed USA game needed.
void CheckPreparedEnglish(const GameBuild& build, const fs::path& game) {
    if (!OffersPortEnglish(&build)) return;
    const std::span<const TranslationFile> corpus = EnglishTranslationFiles();
    CHECK(corpus.size() == 13);
    CHECK(SameLanguages(InstalledTextLanguages(game, &build), TextLanguagesOf(&build)));
    const TranslationProfile& profile = *build.translation;
    const TextLanguage& language = ResolveTextLanguage(&build, kEnglishKey);
    TranslationRecipe recipe{language.suffix, corpus};
    recipe.text_key = "en";
    recipe.text_hashes = EnglishSource("US");
    recipe.source = PtBrSource(profile.source);
    recipe.source_delta = EnglishSource(profile.source);
    recipe.button_overrides = recipe.source_delta;
    const ArchiveTranslation result = TranslateArchive(game / profile.archive, recipe);
    const size_t expected = profile.source == "JP" ? 11971 : 11686;
    CHECK(result.error.empty() && result.overlay && result.corpus == 11992 && result.translated == expected);
    CHECK(result.refused == 11992 - expected);
    CHECK(!result.latin_glyphs && !result.folded && result.latin_cells.empty() && result.visuals == 0);
    std::printf("ENGLISH|%s|%zu of %zu records, %zu kept native\n", build.label, result.translated, result.corpus,
                result.refused);
    if (!result.overlay) return;
    size_t system_sheets = 0;
    for (const auto& [offset, data] : result.overlay->patches) {
        const std::optional<FmsSheet> sheet = ParseFms(data);
        if (!sheet || sheet->records.size() != EXIT_GAME_SYSTEM_MSG_COUNT) continue;
        ++system_sheets;
        CHECK(sheet->records[382] == "Start Game" && sheet->records[385] == "Options" && sheet->records[386] == "Gallery");
        CHECK(sheet->records[1444] == "The ##(COLOR_TOWN_MENU) allows you to select a\ntown facility and quickly move about.");
        std::vector<uint8_t> patched = data;
        const ExitGameLanguage* found = nullptr;
        CHECK(exit_game_text_patch(patched.data(), patched.size(), &found) == EXIT_GAME_TEXT_PATCHED);
        CHECK(found && found->key == kEnglishKey && std::string_view(found->row) == "Exit Game");
    }
    CHECK(system_sheets == 1);
    const auto default_bone = std::find_if(corpus.begin(), corpus.end(),
                                           [](const TranslationFile& file) {
                                               return std::string_view(file.name) == "DefaultBone.json";
                                           });
    CHECK(default_bone != corpus.end());
    size_t messages = 0;
    if (default_bone != corpus.end()) {
        const std::optional<net::Json> sheet = net::Json::parse(
            std::string_view(reinterpret_cast<const char*>(default_bone->data), default_bone->size), 8);
        CHECK(sheet.has_value());
        if (sheet) {
            for (const net::Json& entry : (*sheet)["entries"].items()) {
                const size_t index = size_t(entry["index"].as_int());
                if (index < 1635 || index >= result.default_bone.size()) continue;
                CHECK(result.default_bone[index] == entry["en"].as_string());
                ++messages;
            }
        }
    }
    CHECK(messages == 2049 - 1635);
}

// Russian on a real game: the corpus over the slot, the letters drawn into its font, Exit Game's row in its spelling.
void CheckPreparedRussian(const GameBuild& build, const fs::path& game) {
    const TranslationProfile& profile = *build.translation;
    const TextLanguage& language = ResolveTextLanguage(&build, kRussianKey);
    TranslationRecipe recipe{language.suffix, RussianTranslationFiles()};
    recipe.text_key = "ru";
    recipe.same_arguments = true;
    if (!profile.source.empty()) {
        recipe.source = PtBrSource(profile.source);
        recipe.source_delta = EnglishSource(profile.source);
        recipe.own_delta = RussianSource(profile.source);
    }
    recipe.cyrillic = &profile.cyrillic;
    recipe.cyrillic_glyphs = RussianGlyphs();
    recipe.glyph_table = true;
    const ArchiveTranslation result = TranslateArchive(game / profile.archive, recipe);
    const size_t expected = profile.source.empty() ? 9946 : profile.source == "JP" ? 9926 : 9791;
    CHECK(result.error.empty() && result.overlay && result.corpus == 9946 && result.translated == expected);
    CHECK(result.cyrillic_metrics.size() == CYRILLIC_GLYPH_COUNT && !result.latin_glyphs && result.visuals == 0);
    std::printf("RUSSIAN|%s|%zu of %zu records, %zu kept native\n", build.label, result.translated, result.corpus,
                result.refused);
    if (!result.overlay) return;
    const bool kana = profile.cyrillic.cells == CYRILLIC_CELLS_KANA;
    size_t system_sheets = 0;
    for (const auto& [offset, data] : result.overlay->patches) {
        const std::optional<FmsSheet> sheet = ParseFms(data);
        if (!sheet || sheet->records.size() != EXIT_GAME_SYSTEM_MSG_COUNT) continue;
        ++system_sheets;
        std::vector<uint8_t> patched = data;
        const ExitGameLanguage* found = nullptr;
        CHECK(exit_game_text_patch(patched.data(), patched.size(), &found) == EXIT_GAME_TEXT_PATCHED);
        CHECK(found && found->key == kRussianKey);
        const std::optional<FmsSheet> after = ParseFms(patched);
        CHECK(after && after->records[EXIT_GAME_ROW_RECORD] == (kana ? CyrillicKana("Выйти") : std::string("Выйти")));
    }
    CHECK(system_sheets == 1);
    size_t messages = 0;
    for (size_t index = 1635; index < result.default_bone.size(); ++index) {
        const std::string& line = result.default_bone[index];
        messages += line.find('\xD0') != std::string::npos || line.find('\xD1') != std::string::npos;
    }
    CHECK(messages == 366);
}

// Korean on a real game: the official Korean corpus over the English slot, the Hangul syllables drawn into the main font
// and their pages added to the executable's glyph table after proving every cell was a kanji's.
void CheckPreparedKorean(const GameBuild& build, const fs::path& game) {
    const TranslationProfile& profile = *build.translation;
    if (KoreanTranslationFiles().empty() || profile.hangul.entry.empty()) return;
    const TextLanguage& language = ResolveTextLanguage(&build, kKoreanKey);
    CHECK(language.translation == kPortKorean && language.ps4_id == 1 && language.suffix == "US");
    TranslationRecipe recipe{language.suffix, KoreanTranslationFiles()};
    recipe.text_key = "ko";
    recipe.same_arguments = true;
    recipe.hangul = &profile.hangul;
    recipe.hangul_glyphs = KoreanGlyphs();
    recipe.mark_archive = game / "DRACRO.CPK";
    recipe.glyph_table = true;
    recipe.french_layouts = profile.visuals == VisualSet::kEnglishSlot;
    const ArchiveTranslation result = TranslateArchive(game / profile.archive, recipe);
    CHECK(result.error.empty() && result.overlay);
    CHECK(result.corpus == 11953 && result.translated == 11953 && result.refused == 0 && !result.folded);
    CHECK(result.sheets == 13 && result.hangul_glyphs.size() == 1075 && !result.latin_glyphs);
    CHECK(result.cyrillic_metrics.empty());
    std::printf("KOREAN|%s|%zu of %zu records, %zu sheets, %zu syllables\n", build.label, result.translated, result.corpus,
                result.sheets, result.hangul_glyphs.size());
    if (!result.overlay || result.hangul_glyphs.empty()) return;
    size_t system = 0, quests = 0;
    for (const auto& [offset, data] : result.overlay->patches) {
        (void)offset;
        const std::optional<FmsSheet> sheet = ParseFms(data);
        if (!sheet) continue;
        if (sheet->records.size() == EXIT_GAME_SYSTEM_MSG_COUNT) {
            ++system;
            std::vector<uint8_t> patched = data;
            const ExitGameLanguage* found = nullptr;
            CHECK(exit_game_text_patch(patched.data(), patched.size(), &found) == EXIT_GAME_TEXT_PATCHED);
            CHECK(found && found->key == kKoreanKey && std::string_view(found->row) == "Exit Game");
            const std::optional<FmsSheet> after = ParseFms(patched);
            CHECK(after && found && after->records[EXIT_GAME_ROW_RECORD] == found->row);
        } else if (sheet->records.size() == 200) {
            ++quests;
            CHECK(!sheet->records[160].empty() && !sheet->records[161].empty());
        }
    }
    CHECK(system == 1 && quests == 1);

    BootImage image;
    if (!LoadBootImage(build, image)) return;
    const uint8_t* pages = font_glyph_pages(image.bytes.data(), image.bytes.size(), profile.hangul.probe);
    CHECK(pages != nullptr);
    if (!pages) return;
    CHECK(hangul_glyphs_fit(image.bytes.data(), image.bytes.size(), pages, result.hangul_glyphs.data(),
                            result.hangul_glyphs.size()) == 1);
    std::vector<uint64_t> pointers;
    for (unsigned high = 0; high < 256; ++high) {
        uint64_t pointer = 0;
        std::memcpy(&pointer, pages + size_t(high) * 8, 8);
        pointers.push_back(pointer);
    }
    CHECK(hangul_glyphs_install(image.bytes.data(), image.bytes.size(), pages, result.hangul_glyphs.data(),
                                result.hangul_glyphs.size()) == 1);
    // The page the game reads: the install's own storage, addressed by the pointer the table now holds.
    uint64_t korean_page = 0;
    std::memcpy(&korean_page, pages + size_t(HANGUL_FIRST_PAGE) * 8, 8);
    CHECK(korean_page != 0);
    if (korean_page) {
        const uint8_t* first = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(korean_page));
        CHECK((first[0] | first[1] << 8) == result.hangul_glyphs.front().cell);
        CHECK(first[2] == result.hangul_glyphs.front().width && first[3] == result.hangul_glyphs.front().spacing);
    }
    for (unsigned high = 0; high < 256; ++high) {
        if (high >= HANGUL_FIRST_PAGE && high <= HANGUL_LAST_PAGE) continue;
        uint64_t pointer = 0;
        std::memcpy(&pointer, pages + size_t(high) * 8, 8);
        CHECK(pointer == pointers[high]);
    }
}

void CheckPreparedTranslation(const GameBuild& build, const fs::path& game) {
    const TranslationProfile& profile = *build.translation;
    if (PtBrTranslationFiles().empty()) return;
    const TextLanguage& language = ResolveTextLanguage(&build, kPortugueseBrazilKey);
    TranslationRecipe recipe{language.suffix, PtBrTranslationFiles()};
    if (!profile.source.empty()) recipe.adapted_texts = recipe.source = PtBrSource(profile.source);
    recipe.font_entry = profile.font_entry;
    recipe.mark_archive = game / "DRACRO.CPK";
    recipe.glyph_table = true;
    const ArchiveTranslation result = TranslateArchive(game / profile.archive, recipe);
    CHECK(result.error.empty() && result.overlay && result.corpus == 9866 && !result.folded);
    CHECK(result.latin_glyphs == !profile.font_entry.empty());
    if (!result.overlay) return;
    size_t system_sheets = 0;
    for (const auto& [offset, data] : result.overlay->patches) {
        if (data.size() < 0x20 || std::memcmp(data.data(), "FMSB", 4)) continue;
        uint32_t count = 0;
        std::memcpy(&count, data.data() + 0x14, 4);
        if (count != EXIT_GAME_SYSTEM_MSG_COUNT) continue;
        ++system_sheets;
        if (profile.source == "JP") {
            const std::optional<FmsSheet> served = ParseFms(data);
            CHECK(served && served->records[1444].find("estabelecimento da cidade") != std::string::npos);
        }
        std::vector<uint8_t> sheet = data;
        const ExitGameLanguage* found = nullptr;
        CHECK(exit_game_text_patch(sheet.data(), sheet.size(), &found) == EXIT_GAME_TEXT_PATCHED);
        CHECK(found && found->key == kPortugueseBrazilKey);
        CHECK(found && std::string_view(found->row) == "Sair do Jogo");
    }
    CHECK(system_sheets == 1);

    // The released visuals, on the file that holds each build's stage assets.
    const std::vector<TranslationFile> visuals = PtBrVisualPatches(profile.visuals);
    const bool base_stage = profile.visuals == VisualSet::kBaseStage;
    const fs::path stage_archive = game / profile.visual_archive;
    TranslationRecipe stage{{}, {}};
    stage.visual_patches = visuals;
    stage.french_layouts = !base_stage;
    const ArchiveTranslation staged = TranslateArchive(stage_archive, stage);
    if (!staged.visual_problems.empty()) std::printf("  %s: %s\n", build.label, staged.visual_problems.front().c_str());
    CHECK(staged.error.empty() && staged.overlay && staged.visual_skipped == 0);
    CHECK(staged.visuals == (base_stage ? 4u : 15u));
    std::printf("PT-BR-VISUALS|%s|%zu replacements on %s\n", build.label, staged.visuals, profile.visual_archive);
    if (!base_stage) return;
    // A USA patch never applies to a base file: its targets are not in this archive.
    TranslationRecipe other{{}, {}};
    const std::vector<TranslationFile> usa = PtBrVisualPatches(VisualSet::kEnglishSlot);
    other.visual_patches = usa;
    other.french_layouts = false;
    const ArchiveTranslation refused = TranslateArchive(stage_archive, other);
    CHECK(refused.visuals == 0 && refused.visual_skipped > 0);
}

FixtureReport CheckFixtures(const GameBuild& build) {
    FixtureReport report;
    const fs::path root(DCP_SOURCE_DIR);
    BootImage image;
    if (LoadBootImage(build, image)) {
        report.executable = true;
        const uint8_t* bytes = image.bytes.data();
        const uint64_t size = image.bytes.size();

        // The loader's own entry, with the loader's view of the build, before any patch.
        DcpGameBuild game{};
        CHECK(LoaderBuild(build, game));
        const DcpExecRange executable{0, size};
        const DcpImageView view{bytes, size, &executable, 1};
        DcpFeatureSites located{};
        const int resolved = dcp_resolve_features(&game, &view, 1, 1, &located);
        DcpVoiceSites voice{};
        CHECK(VoiceSitesOf(build, image, voice) == build.voice_language);
        if (build.features_by_signature) {
            if (!located.cheats || !located.ultrawide) {
                std::printf("  %s: cheats %s | ultrawide %s\n", build.label, located.cheat_failure, located.ultrawide_failure);
            }
            CHECK(resolved == 1 && located.cheats && located.ultrawide);
            std::string mismatch;
            CHECK(cheats::LayoutMatches(located.cheat_sites.layout, &mismatch));
            std::vector<DcpExecRange> hooks;
            for (const GuestHook& hook : cheats::HooksAt(located.cheat_sites.hooks, bytes, size)) {
                hooks.push_back({hook.offset, hook.offset + hook.length});
            }
            CHECK(hooks.size() == DCP_CHEAT_HOOKS && !dcp_ranges_overlap(hooks.data(), hooks.size()));
            std::set<uint32_t> functions(std::begin(located.cheat_sites.functions), std::end(located.cheat_sites.functions));
            CHECK(functions.size() == DCP_CHEAT_FUNCTIONS && !functions.count(0));
        } else {
            CHECK(resolved == 0 && !located.cheats && !located.ultrawide);
        }

        DcpExitGameSites exit_game{};
        char exit_failure[200];
        if (!dcp_resolve_exit_game(&game, &view, &exit_game, exit_failure, sizeof(exit_failure))) {
            std::printf("  %s: Exit Game: %s\n", build.label, exit_failure);
        }
        CHECK(dcp_resolve_exit_game(&game, &view, &exit_game, exit_failure, sizeof(exit_failure)) == 1);

        // The executable takes the letters its font lacks; the other builds' fonts have them.
        if (const TranslationProfile& profile = *build.translation; !profile.font_entry.empty()) {
            std::vector<uint8_t> patched = image.bytes;
            const uint8_t* page = latin_glyphs_locate(patched.data(), patched.size(), profile.font_probe);
            CHECK(page != nullptr);
            CHECK(latin_glyphs_install(patched.data(), patched.size(), page));
            if (page) {
                const uint8_t* cedilla = page + 0xE7 * 8;
                CHECK((cedilla[0] | cedilla[1] << 8) >= LATIN_FIRST_CELL);
                CHECK(std::memcmp(cedilla + 2, page + 'c' * 8 + 2, 6) == 0);
            }
        }

        // The executable takes the Russian letters: over the fan package's kana on USA, on a page of their own elsewhere.
        if (const CyrillicFont& cyrillic = build.translation->cyrillic; cyrillic.cells != CYRILLIC_CELLS_NONE) {
            std::vector<uint8_t> patched = image.bytes;
            const CyrillicCells cells = CyrillicCells(cyrillic.cells);
            const uint8_t* pages = font_glyph_pages(patched.data(), patched.size(), cyrillic.probe);
            CHECK(pages && cyrillic_glyphs_fit(patched.data(), patched.size(), pages, cells));
            CyrillicMetrics metrics[CYRILLIC_GLYPH_COUNT];
            for (int i = 0; i < CYRILLIC_GLYPH_COUNT; ++i) metrics[i] = {uint8_t(30 + i % 20), 2};
            CHECK(cyrillic_glyphs_install(patched.data(), patched.size(), pages, cells, metrics));
            for (int i = 0; pages && i < CYRILLIC_GLYPH_COUNT; ++i) {
                const uint16_t code = cells == CYRILLIC_CELLS_KANA ? cyrillic_kana(i) : cyrillic_letter(i);
                uint64_t page_address = 0;
                std::memcpy(&page_address, pages + size_t(code >> 8) * 8, sizeof(page_address));
                const uint8_t* page = cells == CYRILLIC_CELLS_KANA ? patched.data() + page_address
                                                                   : reinterpret_cast<const uint8_t*>(uintptr_t(page_address));
                const uint8_t* entry = page + size_t(code & 0xff) * 8;
                CHECK((entry[0] | entry[1] << 8) == cyrillic_cell(cells, i) && entry[2] == metrics[i].width && entry[3] == 2);
            }
            CHECK(cells == CYRILLIC_CELLS_KANA || !cyrillic_glyphs_fit(patched.data(), patched.size(), pages, cells));
            const uint8_t* before = latin_glyphs_locate(image.bytes.data(), image.bytes.size(), cyrillic.probe);
            const uint8_t* after = latin_glyphs_locate(patched.data(), patched.size(), cyrillic.probe);
            CHECK(before && after && std::memcmp(before, after, 0x80 * 8) == 0);
        }

        std::vector<Patched> ranges = PatchedRanges(build, image, located);
        std::sort(ranges.begin(), ranges.end(), [](const Patched& a, const Patched& b) { return a.begin < b.begin; });
        size_t overlaps = 0, outside = 0;
        for (size_t i = 0; i < ranges.size(); ++i) {
            outside += ranges[i].end > size;
            if (i && ranges[i].begin < ranges[i - 1].end) {
                ++overlaps;
                std::printf("  %s: %s at 0x%llx overlaps %s at 0x%llx\n", build.label, ranges[i].what.c_str(),
                            static_cast<unsigned long long>(ranges[i].begin), ranges[i - 1].what.c_str(),
                            static_cast<unsigned long long>(ranges[i - 1].begin));
            }
        }
        CHECK(overlaps == 0 && outside == 0);

        const GameBuild& owner = ImageOwner(build, size, image.entry);
        const GuestImageId* id = ImageOf(owner);
        CHECK(id && id->size == size && id->entry == image.entry);
        report.patches = overlaps == 0 && outside == 0 && id && id->size == size && id->entry == image.entry;

        uint64_t story = 0, tutorial = 0, found_story = 0, found_tutorial = 0;
        CHECK(skip_offers_locate(bytes, size, Key(build).c_str(), &story, &tutorial) == 1 && story && tutorial);
        CHECK(skip_offers_locate(bytes, size, "unlisted", &found_story, &found_tutorial) == 0);
        CHECK(found_story == story && found_tutorial == tutorial);

        uint64_t gallery = 0, found_gallery = 0;
        CHECK(gallery_unlock_locate(bytes, size, Key(build).c_str(), &gallery) == 1 && gallery);
        CHECK(gallery_unlock_locate(bytes, size, "unlisted", &found_gallery) == 0 && found_gallery == gallery);

        SkipIntroSites intro{}, found_intro{};
        CHECK(skip_intro_locate(bytes, size, Key(build).c_str(), &intro) == 1 && intro.redirect && intro.title);
        CHECK(skip_intro_locate(bytes, size, "unlisted", &found_intro) == 0 && found_intro.redirect == intro.redirect &&
              found_intro.title == intro.title);

        // Only the Japanese builds open with the legal notice; the others have no construction of it to find.
        const bool japan = build.title_id == std::string_view("CUSA07001");
        const SkipIntroNotice expected_notice = japan ? SKIP_INTRO_NOTICE_FOUND : SKIP_INTRO_NOTICE_ABSENT;
        uint64_t notice = 0, found_notice = 0;
        CHECK(skip_intro_locate_notice(bytes, size, Key(build).c_str(), &notice) == expected_notice && (notice != 0) == japan);
        CHECK(skip_intro_locate_notice(bytes, size, "unlisted", &found_notice) == expected_notice && found_notice == notice);

        MenuButtonSites buttons, found_buttons;
        CHECK(menu_buttons_locate(bytes, size, Key(build).c_str(), &buttons) == 1 && buttons.reader);
        CHECK(menu_buttons_locate(bytes, size, "unlisted", &found_buttons) == 0 && found_buttons.reader == buttons.reader &&
              found_buttons.write_count == buttons.write_count);
        CHECK(buttons.write_count == (build.title_id == std::string_view("CUSA10454") ? 2 : 0));

        SystemTypeRecord table{}, searched{};
        CHECK(system_type_locate(bytes, size, image.entry, &table) == 1 && std::string_view(table.build) == owner.label);
        CHECK(system_type_locate(bytes, size, image.entry + 1, &searched) == 2);
        CHECK(searched.sites[0] == table.sites[0] && searched.sites[1] == table.sites[1] && searched.set_text == table.set_text);

        uint32_t lzcnt[LZCNT_SITE_COUNT];
        const LzcntBuild* lzcnt_table = nullptr;
        for (const LzcntBuild& record : lzcnt_builds) {
            if (std::string_view(record.build) == owner.label) lzcnt_table = &record;
        }
        CHECK(lzcnt_compat_locate(bytes, size, lzcnt) == LZCNT_COMPAT_OK);
        CHECK(lzcnt_table && std::equal(std::begin(lzcnt), std::end(lzcnt), lzcnt_table->offsets));

        DcpResolutionSite sites[DCP_RENDER_SIZE_SIGNATURE_COUNT];
        DcpResolutionSignatureResult results[DCP_RENDER_SIZE_SIGNATURE_COUNT];
        CHECK(dcp_find_resolution_sites(bytes, size, dcp_render_size_signatures, DCP_RENDER_SIZE_SIGNATURE_COUNT, sites,
                                        results) == 1);
        std::set<uint32_t> expected, recovered;
        for (const DcpResolutionSite& site : build.resolution_sites.empty() ? owner.resolution_sites : build.resolution_sites)
            expected.insert(site.offset);
        for (const DcpResolutionSite& site : sites) recovered.insert(site.offset);
        CHECK(expected == recovered);

        const int install_failures = g_failures;
        report.native = InstallEverything(build, image, located);
        report.patches = report.patches && g_failures == install_failures;
        report.note = std::to_string(ranges.size()) + " patched ranges, no overlap";
        if (build.features_by_signature) {
            report.note += "; cheats " + std::to_string(DCP_CHEAT_HOOKS) + " hooks, " + std::to_string(DCP_CHEAT_FUNCTIONS) +
                           " functions, " + std::to_string(DCP_LAYOUT_COUNT) + " layout fields located";
        }
    }

    const fs::path image_dir = ImageFolder(build);
    if (fs::is_directory(image_dir)) {
        report.image_identity = BuildOfImageDir(image_dir.string().c_str()) == &build;
        CHECK(report.image_identity);
    }
    const fs::path prepared = root / "game" / "prepared" / build.folder;
    if (fs::is_directory(prepared)) {
        report.prepared = true;
        CheckPreparedTranslation(build, prepared);
        const GameCheck check = CheckGameTree(prepared);
        if (check.state != GameFileState::kValid || check.build != &build) {
            std::printf("  %s: prepared folder: %s\n", build.label, check.detail.c_str());
        }
        CHECK(check.state == GameFileState::kValid && check.build == &build);
        CHECK(check.eboot_sha256 == build.eboot_sha256);
        CHECK(SameLanguages(InstalledTextLanguages(prepared, &build), TextLanguagesOf(&build)));
        CheckPreparedEnglish(build, prepared);
        CheckPreparedRussian(build, prepared);
        CheckPreparedKorean(build, prepared);
        CHECK(build.regional_archive == nullptr || fs::is_regular_file(prepared / build.regional_archive));
        for (const int language : {int(DCP_VOICE_ENGLISH), int(DCP_VOICE_JAPANESE)}) {
            const unsigned banks = VoiceLanguageCategories(prepared, language);
            if (banks != DCP_VOICE_ALL_CATEGORIES) {
                std::printf("  %s: Voice Language %s banks 0x%x\n", build.label, dcp_voice_language_key(language), banks);
            }
            CHECK(banks == DCP_VOICE_ALL_CATEGORIES);
        }
        CHECK(VoiceLanguagesOffered(prepared, &build).size() == (build.voice_language ? 2u : 0u));

        const std::string xbox = ReadText("launcher/prompts/xbox-prompts.dcpx");
        const std::optional<BlockPatch> prompts = ParseBlockPatch(AsBytes(xbox));
        std::string why;
        const bool fits = prompts && PromptPatchFits(prepared, build, *prompts, &why);
        if (!fits) {
            std::printf("  %s: Xbox prompts: %s\n", build.label, why.c_str());
        }
        CHECK(fits && XboxPromptsAvailable(prepared, build, AsBytes(xbox)));
        CHECK(!PromptArchives(prepared, build).empty());

        const std::optional<BlockPatch> spider = ParseBlockPatch(AsBytes(ReadText("launcher/prompts/arachnophobia-spider.dcpx")));
        CpkArchive shared;
        const CpkEntry* atlas = shared.Open(prepared / "DRACRO.CPK") ? shared.Find(kSpiderEntry) : nullptr;
        CHECK(spider && spider->targets.size() == 1 && spider->targets[0].name == kSpiderEntry && atlas);
        if (spider && atlas) {
            const std::vector<uint8_t> data = shared.Read(*atlas);
            const uint32_t crc = Crc32(data);
            const BlockPatchTarget& target = spider->targets[0];
            CHECK(data.size() == target.size && (crc == target.crc_before || crc == target.crc_after));
        }
    }
    return report;
}

void PrintContract(const parity::ContractResult& contract) {
    for (const GameBuild& build : SupportedBuilds()) {
        std::printf("CONTRACT-BUILD|%s|%s|%zu features\n", build.label, contract.Passes(build.label) ? "PASS" : "FAIL",
                    contract.features.size());
        for (const std::string& feature : contract.features)
            std::printf("CONTRACT|%s|%s|%s\n", build.label, feature.c_str(), parity::PathName(contract.paths.at(build.label).at(feature)));
    }
    for (const std::string& difference : contract.differences) std::printf("CONTRACT-DIFFERENCE|%s\n", difference.c_str());
    std::printf("contract: %d checks, %d failed\n", contract.checks, contract.failures);
    std::printf("GROUP|parity-contract|%s\n", contract.failures == 0 ? "PASS" : "FAIL");
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "voice") {
        TestVoiceImages();
        std::printf("%d checks, %d failed\n", g_checks, g_failures);
        return g_failures ? 1 : 0;
    }
    // dcp-build-parity-tests korean: the Korean profile contract and the real Korean corpus of every prepared folder.
    if (argc == 2 && std::string_view(argv[1]) == "korean") {
        TestContract();
        TestEuropeBuild();
        for (const GameBuild& build : SupportedBuilds()) {
            g_scope = build.label;
            const fs::path prepared = fs::path(DCP_SOURCE_DIR) / "game" / "prepared" / build.folder;
            if (fs::is_directory(prepared)) CheckPreparedKorean(build, prepared);
        }
        std::printf("%d checks, %d failed\n", g_checks, g_failures);
        std::printf("GROUP|parity-korean|%s\n", g_failures == 0 ? "PASS" : "FAIL");
        return g_failures ? 1 : 0;
    }
    // dcp-build-parity-tests contract: the parity contract alone, without any game file.
    if (argc == 2 && std::string_view(argv[1]) == "contract") {
        const parity::ContractResult contract = parity::RunBuildContract();
        PrintContract(contract);
        return contract.failures ? 1 : 0;
    }
    // dcp-build-parity-tests touchscreen: every feature installed together on each local executable, the touch hooks last.
    if (argc == 2 && std::string_view(argv[1]) == "touchscreen") {
        int installed = 0;
        for (const GameBuild& build : SupportedBuilds()) {
            g_scope = build.label;
            BootImage image;
            if (!LoadBootImage(build, image)) {
                std::printf("TOUCH-OVERLAP|%s|NO_FIXTURE\n", build.label);
                continue;
            }
            const int before = g_failures;
            const DcpExecRange executable{0, image.bytes.size()};
            const DcpImageView view{image.bytes.data(), image.bytes.size(), &executable, 1};
            const DcpGameBuild game = LoaderView(build);
            DcpFeatureSites located{};
            dcp_resolve_features(&game, &view, 1, 1, &located);
            InstallEverything(build, image, located);
            ++installed;
            std::printf("TOUCH-OVERLAP|%s|%s\n", build.label, g_failures == before ? "PASS" : "FAIL");
        }
        std::printf("%d checks, %d failed, %d local executables\n", g_checks, g_failures, installed);
        std::printf("GROUP|parity-touchscreen|%s\n", g_failures == 0 ? "PASS" : "FAIL");
        return g_failures ? 1 : 0;
    }
    TestContract();
    TestGlobalFeatures();
    TestSkipIntroLanguages();
    TestUnlockGalleryLanguages();
    TestMenuButtonsLanguages();
    TestExitGameLanguages();
    TestDisabledFeatureCannotPass();
    TestUpdateParity();
    TestGateConsistency();
    TestResolutionStrategy();
    TestSyntheticRenderLocator();
    TestSyntheticLzcnt();
    TestEuropeBuild();
    g_contract = parity::RunBuildContract();
    PrintContract(g_contract);
    g_checks += g_contract.checks;
    g_failures += g_contract.failures;
    for (const auto& [scope, failures] : g_contract.build_failures) g_scope_failures[scope] += failures;
    TestProofNeedsEvidence();
    TestOnline();
    TestUnknownBuilds();
    TestLauncherAgreesWithLoader();

    std::map<std::string, FixtureReport> reports;
    for (const GameBuild& build : SupportedBuilds()) {
        g_scope = build.label;
        reports[build.label] = CheckFixtures(build);
    }

    std::printf("\n");
    int shared_failures = g_scope_failures["contract"] + g_scope_failures["synthetic"] + g_scope_failures["unknown"];
    struct Evidence {
        size_t real = 0, log = 0, contract = 0, fixtures = 0, uncovered = 0;
        std::string missing;
    };
    Evidence evidence[kFeatureCount];
#ifdef _WIN32
    const char* const kPlatform = "windows";
#else
    const char* const kPlatform = "linux";
#endif
    int matrix_failures = 0;
    for (const GameBuild& build : SupportedBuilds()) {
        const FixtureReport& report = reports[build.label];
        const Contract* row = FindContract(build.label);
        std::string missing;
        for (size_t f = 0; row && f < kFeatureCount; ++f) {
            Evidence& item = evidence[f];
            switch (ProofOf(build, *row, Feature(f), report)) {
            case Proof::kRealExecutable: ++item.real; break;
            case Proof::kReporterLog: ++item.log; break;
            case Proof::kContract: ++item.contract; break;
            case Proof::kStatic: ++item.fixtures; break;
            case Proof::kNotNeeded: break;
            case Proof::kUncovered:
                ++item.uncovered;
                item.missing += (item.missing.empty() ? "" : ", ") + Key(build);
                missing += (missing.empty() ? "" : ", ") + std::string(kFeatureNames[f]);
                break;
            }
        }
        const bool failed = g_scope_failures[build.label] > 0 || shared_failures > 0 || !missing.empty();
        std::string detail = "automated contract";
        if (!missing.empty()) detail += " lacks " + missing;
        detail += report.executable ? "; real executable" : "; real executable not here (optional)";
        if (report.executable && !report.note.empty()) detail += ": " + report.note;
        detail += report.prepared ? "; prepared folder" : "; no prepared folder (optional)";
        std::printf("PARITY-BUILD|%s|%s|%s\n", build.label, failed ? "FAIL" : "PASS", detail.c_str());
        const char* readiness = NativeEnglishSlot(build) ? "ready: native English"
                                : report.prepared        ? "ready: built-in (served on real data)"
                                                         : "ready: built-in (static)";
        std::printf("PARITY-ENGLISH|%s|ready|%s\n", build.label, readiness);

        const bool save_profile = ProTitleInfo(build.title_id) != nullptr &&
                                  std::find(std::begin(kProTitleIds), std::end(kProTitleIds), build.title_id) != std::end(kProTitleIds);
        const bool online_feature = row && ProofOf(build, *row, kOnlinePlay, report) == Proof::kRealExecutable &&
                                    g_tally[kOnlinePlay].failures.find(build.label) == std::string::npos;
        const auto state = [&](bool proven, bool contract) {
            return report.executable ? (proven ? "PASS" : "FAIL") : contract ? "SYNTHETIC" : "FAIL";
        };
        const char* editor = save_profile ? state(report.native.character_editor, g_contract.Covers("Appearance Editor hooks") &&
                                                                                      g_contract.Covers("Character stat hooks"))
                                          : "FAIL";
        const char* chat = state(report.native.quick_chat, g_contract.Covers("Quick Chat"));
        const char* online = state(online_feature && report.native.online,
                                   ProofOf(build, *row, kOnlinePlay, report) != Proof::kUncovered &&
                                       g_tally[kOnlinePlay].failures.find(build.label) == std::string::npos);
        const char* patches = state(report.patches && report.image_identity, g_contract.Passes(build.label));
        const auto stands = [](std::string_view cell) { return cell != "FAIL"; };
        const bool all = stands(editor) && stands(chat) && stands(online) && stands(patches);
        const char* verdict = failed || !all ? "FAIL" : "PASS";
        matrix_failures += std::string_view(verdict) == "FAIL";
        std::printf("MATRIX|%s|%s|CHAR_EDITOR=%s|QUICK_CHAT=%s|ONLINE=%s|PATCHES=%s|%s\n", build.label, kPlatform, editor, chat,
                    online, patches, verdict);
    }
    const size_t builds = SupportedBuilds().size();
    for (size_t f = 0; f < kFeatureCount; ++f) {
        const FeatureTally& tally = g_tally[f];
        const Evidence& item = evidence[f];
        const char* verdict = tally.passed != builds || shared_failures || item.uncovered ? "FAIL " : "PASS ";
        const size_t applicable = f == kEnglishPort ? builds - tally.native : builds;
        std::string status = verdict + std::to_string(applicable - item.uncovered) + "/" + std::to_string(applicable);
        std::string behind;
        const auto add = [&](size_t count, const char* what) {
            if (count) behind += (behind.empty() ? "" : ", ") + std::to_string(count) + " " + what;
        };
        add(item.real, "real executable");
        add(item.log, "reporter log");
        add(item.contract, "contract");
        add(item.fixtures, "fixtures");
        if (!behind.empty()) status += " (" + behind + ")";
        if (item.uncovered) status += "; UNCOVERED: " + item.missing;
        if (tally.native && f == kEnglishPort) {
            status += " (" + std::to_string(tally.native) + " native English, not applicable)";
        } else if (tally.native) {
            status += " (" + std::to_string(tally.passed - tally.native) + " toggle, " + std::to_string(tally.native) +
                      " native)";
        }
        if (!tally.failures.empty()) status += " (" + tally.failures + ")";
        std::printf("PARITY-FEATURE|%s|%s\n", kFeatureNames[f], status.c_str());
    }
    std::printf("%d checks, %d failed, %d release matrix build(s) failed\n", g_checks, g_failures, matrix_failures);
    return g_failures || matrix_failures ? 1 : 0;
}
