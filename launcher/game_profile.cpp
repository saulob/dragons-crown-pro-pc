#include "game_profile.h"

#include <string_view>

#include "cyrillic_glyphs.h"
#include "localization/ui_text.h"

namespace dcp {
namespace {

constexpr int kWidth = 0;
constexpr int kHeight = 1;

// The render size instructions of the US eboot, in the order the game picks the base PS4 and PS4 Pro sizes.
constexpr DcpResolutionSite kUsResolutionSites[] = {
    {0x5997a8, 1, {0xb8}, 1920, kWidth},  {0x5997ad, 1, {0xb9}, 3840, kWidth},
    {0x5997c3, 1, {0xb8}, 1080, kHeight},  {0x5997c8, 1, {0xb9}, 2160, kHeight},
    {0x599921, 1, {0xb8}, 1920, kWidth},  {0x599926, 1, {0xb9}, 3840, kWidth},
    {0x59993c, 1, {0xb8}, 1080, kHeight},  {0x599941, 1, {0xb9}, 2160, kHeight},
    {0x599b2f, 1, {0xb8}, 3840, kWidth},  {0x599b34, 1, {0xbb}, 1920, kWidth},
    {0x599b39, 2, {0x41, 0xbe}, 1920, kWidth},  {0x599b4a, 2, {0x41, 0xbd}, 2160, kHeight},
    {0x599b50, 1, {0xba}, 1080, kHeight},  {0x599b5a, 2, {0x41, 0xbf}, 1080, kHeight},
    {0x599b79, 1, {0xb8}, 3840, kWidth},  {0x599ddc, 1, {0xb9}, 3840, kWidth},
    {0x599de1, 1, {0xb8}, 1920, kWidth},  {0x599dfc, 1, {0xb9}, 2160, kHeight},
    {0x599e01, 1, {0xb8}, 1080, kHeight},  {0x59a004, 1, {0xb8}, 3840, kWidth},
    {0x59a009, 2, {0x41, 0xbc}, 1920, kWidth},  {0x59a023, 1, {0xb8}, 2160, kHeight},
    {0x59a028, 2, {0x41, 0xb8}, 1080, kHeight},
};

constexpr DcpResolutionSite kAsiaResolutionSites[] = {
    {0x5978a8, 1, {0xb8}, 1920, kWidth},  {0x5978ad, 1, {0xb9}, 3840, kWidth},
    {0x5978c3, 1, {0xb8}, 1080, kHeight},  {0x5978c8, 1, {0xb9}, 2160, kHeight},
    {0x597a21, 1, {0xb8}, 1920, kWidth},  {0x597a26, 1, {0xb9}, 3840, kWidth},
    {0x597a3c, 1, {0xb8}, 1080, kHeight},  {0x597a41, 1, {0xb9}, 2160, kHeight},
    {0x597c2f, 1, {0xb8}, 3840, kWidth},  {0x597c34, 1, {0xbb}, 1920, kWidth},
    {0x597c39, 2, {0x41, 0xbe}, 1920, kWidth},  {0x597c4a, 2, {0x41, 0xbd}, 2160, kHeight},
    {0x597c50, 1, {0xba}, 1080, kHeight},  {0x597c5a, 2, {0x41, 0xbf}, 1080, kHeight},
    {0x597c79, 1, {0xb8}, 3840, kWidth},  {0x597edc, 1, {0xb9}, 3840, kWidth},
    {0x597ee1, 1, {0xb8}, 1920, kWidth},  {0x597efc, 1, {0xb9}, 2160, kHeight},
    {0x597f01, 1, {0xb8}, 1080, kHeight},  {0x598104, 1, {0xb8}, 3840, kWidth},
    {0x598109, 2, {0x41, 0xbc}, 1920, kWidth},  {0x598123, 1, {0xb8}, 2160, kHeight},
    {0x598128, 2, {0x41, 0xb8}, 1080, kHeight},
};

constexpr DcpResolutionSite kJapan100ResolutionSites[] = {
    {0x597848, 1, {0xb8}, 1920, kWidth},  {0x59784d, 1, {0xb9}, 3840, kWidth},
    {0x597863, 1, {0xb8}, 1080, kHeight},  {0x597868, 1, {0xb9}, 2160, kHeight},
    {0x5979c1, 1, {0xb8}, 1920, kWidth},  {0x5979c6, 1, {0xb9}, 3840, kWidth},
    {0x5979dc, 1, {0xb8}, 1080, kHeight},  {0x5979e1, 1, {0xb9}, 2160, kHeight},
    {0x597bcf, 1, {0xb8}, 3840, kWidth},  {0x597bd4, 1, {0xbb}, 1920, kWidth},
    {0x597bd9, 2, {0x41, 0xbe}, 1920, kWidth},  {0x597bea, 2, {0x41, 0xbd}, 2160, kHeight},
    {0x597bf0, 1, {0xba}, 1080, kHeight},  {0x597bfa, 2, {0x41, 0xbf}, 1080, kHeight},
    {0x597c19, 1, {0xb8}, 3840, kWidth},  {0x597e7c, 1, {0xb9}, 3840, kWidth},
    {0x597e81, 1, {0xb8}, 1920, kWidth},  {0x597e9c, 1, {0xb9}, 2160, kHeight},
    {0x597ea1, 1, {0xb8}, 1080, kHeight},  {0x5980a4, 1, {0xb8}, 3840, kWidth},
    {0x5980a9, 2, {0x41, 0xbc}, 1920, kWidth},  {0x5980c3, 1, {0xb8}, 2160, kHeight},
    {0x5980c8, 2, {0x41, 0xb8}, 1080, kHeight},
};

constexpr DcpResolutionSite kJapan102ResolutionSites[] = {
    {0x597778, 1, {0xb8}, 1920, kWidth},  {0x59777d, 1, {0xb9}, 3840, kWidth},
    {0x597793, 1, {0xb8}, 1080, kHeight},  {0x597798, 1, {0xb9}, 2160, kHeight},
    {0x5978f1, 1, {0xb8}, 1920, kWidth},  {0x5978f6, 1, {0xb9}, 3840, kWidth},
    {0x59790c, 1, {0xb8}, 1080, kHeight},  {0x597911, 1, {0xb9}, 2160, kHeight},
    {0x597aff, 1, {0xb8}, 3840, kWidth},  {0x597b04, 1, {0xbb}, 1920, kWidth},
    {0x597b09, 2, {0x41, 0xbe}, 1920, kWidth},  {0x597b1a, 2, {0x41, 0xbd}, 2160, kHeight},
    {0x597b20, 1, {0xba}, 1080, kHeight},  {0x597b2a, 2, {0x41, 0xbf}, 1080, kHeight},
    {0x597b49, 1, {0xb8}, 3840, kWidth},  {0x597dac, 1, {0xb9}, 3840, kWidth},
    {0x597db1, 1, {0xb8}, 1920, kWidth},  {0x597dcc, 1, {0xb9}, 2160, kHeight},
    {0x597dd1, 1, {0xb8}, 1080, kHeight},  {0x597fd4, 1, {0xb8}, 3840, kWidth},
    {0x597fd9, 2, {0x41, 0xbc}, 1920, kWidth},  {0x597ff3, 1, {0xb8}, 2160, kHeight},
    {0x597ff8, 2, {0x41, 0xb8}, 1080, kHeight},
};

constexpr DcpResolutionSite kJapan103ResolutionSites[] = {
    {0x597838, 1, {0xb8}, 1920, kWidth},  {0x59783d, 1, {0xb9}, 3840, kWidth},
    {0x597853, 1, {0xb8}, 1080, kHeight},  {0x597858, 1, {0xb9}, 2160, kHeight},
    {0x5979b1, 1, {0xb8}, 1920, kWidth},  {0x5979b6, 1, {0xb9}, 3840, kWidth},
    {0x5979cc, 1, {0xb8}, 1080, kHeight},  {0x5979d1, 1, {0xb9}, 2160, kHeight},
    {0x597bbf, 1, {0xb8}, 3840, kWidth},  {0x597bc4, 1, {0xbb}, 1920, kWidth},
    {0x597bc9, 2, {0x41, 0xbe}, 1920, kWidth},  {0x597bda, 2, {0x41, 0xbd}, 2160, kHeight},
    {0x597be0, 1, {0xba}, 1080, kHeight},  {0x597bea, 2, {0x41, 0xbf}, 1080, kHeight},
    {0x597c09, 1, {0xb8}, 3840, kWidth},  {0x597e6c, 1, {0xb9}, 3840, kWidth},
    {0x597e71, 1, {0xb8}, 1920, kWidth},  {0x597e8c, 1, {0xb9}, 2160, kHeight},
    {0x597e91, 1, {0xb8}, 1080, kHeight},  {0x598094, 1, {0xb8}, 3840, kWidth},
    {0x598099, 2, {0x41, 0xbc}, 1920, kWidth},  {0x5980b3, 1, {0xb8}, 2160, kHeight},
    {0x5980b8, 2, {0x41, 0xb8}, 1080, kHeight},
};

constexpr PackageLayer kUsLayers[] = {{"01.00", "01.03", false}};
constexpr PackageLayer kUs101Layers[] = {{"01.00", "01.03", false}, {"01.01", "01.03", true}};
constexpr PackageLayer kJapanBaseLayers[] = {{"01.00", "01.00", false}};
constexpr PackageLayer kJapan102Layers[] = {{"01.00", "01.00", false}, {"01.02", "01.00", true}};
constexpr PackageLayer kJapan103Layers[] = {{"01.00", "01.00", false}, {"01.03", "01.00", true}};
constexpr PackageLayer kAsia100Layers[] = {{"01.00", "01.02", false}};
constexpr PackageLayer kAsia102Layers[] = {{"01.00", "01.02", false}, {"01.02", "01.00", true}};
constexpr PackageLayer kEuropeLayers[] = {{"01.00", "01.03", false}};

constexpr const char* kDiscmapPatchFiles[] = {"sce_discmap_patch.plt"};

constexpr TextLanguage kWesternLanguages[] = {
    {"english", "English", 1, "US"}, {"french", "French", 2, "FR"}, {"german", "German", 4, "DE"},
    {"italian", "Italian", 5, "IT"}, {"spanish", "Spanish", 3, "ES"},
};
constexpr TextLanguage kAsiaLanguages[] = {{"traditional_chinese", "Traditional Chinese", 10, "CT"},
                                           {"korean", "Korean", 9, "KR"}};
// The Japanese executables never read the system language: their only text is DRACRO.CPK's unsuffixed sheets.
constexpr TextLanguage kJapaneseLanguages[] = {{"japanese", "Japanese", 0, {}}};

// Brazilian Portuguese, Korean and Russian are the port's translations of a native slot (game_translation.h): the game
// runs in that language. Korean draws its Hangul into the main font over kanji cells (src/hangul_glyphs.h).
constexpr TextLanguage kWesternOffered[] = {
    {"english", "English", 1, "US"}, {"french", "French", 2, "FR"}, {"german", "German", 4, "DE"},
    {"italian", "Italian", 5, "IT"}, {kKoreanKey, "Korean", 1, "US", kPortKorean},
    {kPortugueseBrazilKey, "Portuguese (Brazil)", 1, "US", "pt-BR"},
    {kRussianKey, "Russian", 1, "US", kPortRussian}, {"spanish", "Spanish", 3, "ES"},
};
// English shares the native key: a build with its own English slot plays that, the others the port's own text.
constexpr TextLanguage kAsiaOffered[] = {kAsiaLanguages[0], kAsiaLanguages[1], {kEnglishKey, "English", 10, "CT", kPortEnglish},
                                         {kPortugueseBrazilKey, "Portuguese (Brazil)", 10, "CT", "pt-BR"},
                                         {kRussianKey, "Russian", 10, "CT", kPortRussian}};
constexpr TextLanguage kJapaneseOffered[] = {kJapaneseLanguages[0], {kEnglishKey, "English", 0, {}, kPortEnglish},
                                             {kPortugueseBrazilKey, "Portuguese (Brazil)", 0, {}, "pt-BR"},
                                             {kRussianKey, "Russian", 0, {}, kPortRussian}};

// The USA and European fonts take the Russian letters where the fan package draws them, over kana; U+3060 is one of them.
constexpr CyrillicFont kKanaCyrillic = {"other/fontUTF16.ftx", 0x3060, CYRILLIC_CELLS_KANA};
// U+4E9C (亜) is in the USA and European main fonts only; their kanji cells take the Hangul.
constexpr TranslationProfile kUsaTranslation = {kWesternOffered, "DRACRO_US.CPK", {}, {}, 0, "DRACRO_US.CPK",
                                                VisualSet::kEnglishSlot, kKanaCyrillic, {"other/fontUTF16.ftx", 0x4E9C}};
constexpr TranslationProfile kEuropeTranslation = {kWesternOffered, "DRACRO_EU.CPK", {}, {}, 0, "DRACRO_EU.CPK",
                                                   VisualSet::kEnglishSlot, kKanaCyrillic, {"other/fontUTF16.ftx", 0x4E9C}};
constexpr TranslationProfile kJapanTranslation = {kJapaneseOffered, "DRACRO.CPK", "JP", "other/fontUTF16.ftx", 0x4F53,
                                                  "DRACRO.CPK", VisualSet::kBaseStage,
                                                  {"other/fontUTF16.ftx", 0x4F53, CYRILLIC_CELLS_FREE}};
constexpr TranslationProfile kAsiaTranslation = {kAsiaOffered, "DRACRO_CK.CPK", "CT", "other/CT_fontUTF16.ftx", 0x9AD4,
                                                 "DRACRO.CPK", VisualSet::kBaseStage,
                                                 {"other/CT_fontUTF16.ftx", 0x9AD4, CYRILLIC_CELLS_FREE}};

constexpr GameBuild kGameBuilds[] = {
    {
        "CUSA10454",
        "UP2611-CUSA10454_00-DRAGONSCROWNPRO1",
        "1.00",
        "v1.03",
        "f9bff150c4c28507096e7e143a07492063ed89bf05ac6cb995a55a0946e3508a",
        "DRACRO_US.CPK",
        {},
        "CUSA10454 1.00 USA",
        "USA",
        true,
        true,
        true,
        true,
        kUsLayers,
        kUsResolutionSites,
        kWesternLanguages,
        &kUsaTranslation,
        false,
        false,
        false,
        true,
        true,
        false,
        true,
        "92338cee6f3856d94dbccbc912104d631d66a477f2d73d350646c3022229c233",
        true,
    },
    {
        "CUSA10454",
        "UP2611-CUSA10454_00-DRAGONSCROWNPRO1",
        "1.01",
        "CUSA10454-1.01",
        "434b3bb43f407990f7b861ed57b8007ba459d63af25b1511ce7489be94c908c0",
        "DRACRO_US.CPK",
        kDiscmapPatchFiles,
        "CUSA10454 1.01 USA",
        "USA",
        true,
        true,
        true,
        true,
        kUs101Layers,
        {},
        kWesternLanguages,
        &kUsaTranslation,
        true,
        true,
        true,
        true,
        true,
        false,
        true,
        "63f10bda03c57d31bd40e31ad3d1b04c4877d5cae441b93bd9443100e1d8a005",
        true,
    },
    {
        "CUSA07001",
        "JP0005-CUSA07001_00-DRAGONSCROWN0001",
        "1.00",
        "CUSA07001-1.00",
        "e838e5c551f4ea2d13a13246dcd5474a888c56aa8abf5110f1219c0ceb0ae05f",
        nullptr,
        {},
        "CUSA07001 1.00 Japan",
        "Japan",
        true,
        true,
        true,
        true,
        kJapanBaseLayers,
        kJapan100ResolutionSites,
        kJapaneseLanguages,
        &kJapanTranslation,
        false,
        false,
        true,
        true,
        true,
        false,
        true,
        "d9d5d1c65606b0e3eafe769deba2229ecf49c7a41acf72848bde8420a7e0aa9c",
        true,
    },
    {
        "CUSA07001",
        "JP0005-CUSA07001_00-DRAGONSCROWN0001",
        "1.02",
        "CUSA07001-1.02",
        "e512685aef4fa1e50eafec8c9699b611992356cbae84e9b0147febceb49843fe",
        "DRACRO_PATCH_JP.CPK",
        kDiscmapPatchFiles,
        "CUSA07001 1.02 Japan",
        "Japan",
        true,
        true,
        true,
        true,
        kJapan102Layers,
        kJapan102ResolutionSites,
        kJapaneseLanguages,
        &kJapanTranslation,
        false,
        false,
        true,
        true,
        true,
        false,
        true,
        "154577c527f7e571ec7357a44af67f53453f51f08a9d7f9e91a0a57466463a6e",
        true,
    },
    {
        "CUSA07001",
        "JP0005-CUSA07001_00-DRAGONSCROWN0001",
        "1.03",
        "CUSA07001-1.03",
        "dccfd331b02d462f6586330664b230a887928ed1b3909f8625b49623630d1a64",
        "DRACRO_PATCH_JP.CPK",
        kDiscmapPatchFiles,
        "CUSA07001 1.03 Japan",
        "Japan",
        true,
        true,
        true,
        true,
        kJapan103Layers,
        kJapan103ResolutionSites,
        kJapaneseLanguages,
        &kJapanTranslation,
        false,
        false,
        true,
        true,
        true,
        false,
        true,
        "484fd3a2278da01c9d54e7ee525d4d97c377f6f29249de2e5546490a048cf69f",
        true,
    },
    {
        "CUSA10209",
        "HP0177-CUSA10209_00-DRAGONSCROWN0001",
        "1.00",
        "CUSA10209-1.00",
        "d37cbc39d84524dd38b818a18bba26ec556bb13e075c493fc927163fec8d039b",
        "DRACRO_CK.CPK",
        {},
        "CUSA10209 1.00 Asia/Hong Kong",
        "Asia/Hong Kong",
        true,
        true,
        true,
        true,
        kAsia100Layers,
        kAsiaResolutionSites,
        kAsiaLanguages,
        &kAsiaTranslation,
        false,
        false,
        true,
        true,
        true,
        false,
        true,
        "2a0288171ca0b7323951db5f04d01ae3cfe3138e2daa7c514d468c4306f1fd0f",
        true,
    },
    {
        "CUSA10209",
        "HP0177-CUSA10209_00-DRAGONSCROWN0001",
        "1.02",
        "CUSA10209-1.02",
        "927a3d0f73284b52e87e6f22dc4ecbea6350450182a94c1dc20d76907b086ac5",
        "DRACRO_CK.CPK",
        {},
        "CUSA10209 1.02 Asia/Hong Kong",
        "Asia/Hong Kong",
        true,
        true,
        true,
        true,
        kAsia102Layers,
        {},
        kAsiaLanguages,
        &kAsiaTranslation,
        true,
        false,
        true,
        true,
        true,
        false,
        true,
        nullptr,
        true,
    },
    {
        "CUSA10487",
        "EP2475-CUSA10487_00-DRAGONSCROWNPRO1",
        "1.03",
        "CUSA10487-1.03",
        "25c58f473337bc1da768d86e4cd12fe8a15e4af48e0826ac9a857fd9e3c09845",
        "DRACRO_EU.CPK",
        {},
        "CUSA10487 1.03 Europe",
        "Europe",
        true,
        true,
        true,
        true,
        kEuropeLayers,
        {},
        kWesternLanguages,
        &kEuropeTranslation,
        true,
        false,
        true,
        true,
        true,
        true,
        true,
        "3881ffacb94bccd993caf3d142c83839f97bb762958903f6e0deaf7aa4c0a294",
        true,
    },
};

bool SameLayer(const PackageLayer& a, const PackageLayer& b) {
    return std::string_view(a.app_ver) == b.app_ver && std::string_view(a.sfo_version) == b.sfo_version &&
           a.update == b.update;
}

// PS4 metadata is "NN.NN"; the launcher shows "N.NN".
std::string DisplayVersion(std::string_view version) {
    size_t first = 0;
    while (first + 1 < version.size() && version[first] == '0' && version[first + 1] != '.') {
        ++first;
    }
    return std::string(version.substr(first));
}

} // namespace

std::span<const GameBuild> SupportedBuilds() {
    return kGameBuilds;
}

const PackageLayer& FinishedLayer(const GameBuild& build) {
    return build.layers.back();
}

std::string BuildMetadataText(const GameBuild& build) {
    const PackageLayer& finished = FinishedLayer(build);
    return "APP_VER " + DisplayVersion(finished.app_ver) + " \xC2\xB7 VERSION " + DisplayVersion(finished.sfo_version);
}

std::string BuildDisplayName(const GameBuild& build) {
    const std::string_view label = build.label ? build.label : "";
    const std::string_view region = build.region ? build.region : "";
    if (region.empty() || label.find(region) != std::string_view::npos) {
        return std::string(label);
    }
    return std::string(label) + " \xC2\xB7 " + std::string(region);
}

const GameBuild* BaseBuildOf(const GameBuild& build, std::span<const GameBuild> builds) {
    if (build.layers.size() < 2) {
        return nullptr;
    }
    for (const GameBuild& candidate : builds) {
        if (std::string_view(candidate.title_id) == build.title_id && candidate.layers.size() == 1 &&
            SameLayer(candidate.layers.front(), build.layers.front())) {
            return &candidate;
        }
    }
    return nullptr;
}

std::span<const TextLanguage> TextLanguagesOf(const GameBuild* build) {
    return build ? build->translation->offered : std::span<const TextLanguage>(kWesternLanguages);
}

bool RestrictedToNativeResolution(const GameBuild* build) {
    return build && build->resolution_sites.empty() && !build->resolution_by_signature;
}

const TextLanguage& ResolveTextLanguage(std::span<const TextLanguage> languages, std::string_view key) {
    for (const TextLanguage& language : languages) {
        if (language.key == key) {
            return language;
        }
    }
    return languages.front();
}

const TextLanguage& ResolveTextLanguage(const GameBuild* build, std::string_view key) {
    return ResolveTextLanguage(TextLanguagesOf(build), key);
}

const TextLanguage& LauncherDisplayLanguage(const GameBuild* build, std::string_view key) {
    return ResolveTextLanguage(build, key == kPortugueseBrazilKey ? kPortugueseBrazilKey : kEnglishKey);
}

std::string SupportedBuildsText() {
    const std::span<const GameBuild> builds = SupportedBuilds();
    std::string text;
    for (size_t i = 0; i < builds.size(); ++i) {
        if (i > 0) {
            text += i + 1 == builds.size() ? Tr(" and ") : ", ";
        }
        text += builds[i].label;
    }
    return text;
}

} // namespace dcp
