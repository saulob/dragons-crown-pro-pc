// The sidebar's page icons: the SVGs of assets/launcher/icons compiled into the executable, drawn at the exact pixel
// size the sidebar or an icon button asks for.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "options.h"

namespace dcp {

struct PageIconAsset {
    PageId page;
    const char* file;
    float optical_scale;  // share of the icon box taken by the artwork's longer side
};

struct FileIconAsset {
    const char* file;
    float optical_scale;
    // Comma-separated SVG shape ids to draw, placed as in the whole artwork so layers line up; null draws every shape.
    const char* shapes = nullptr;
    // The artwork's own colours instead of white to be tinted: a project's official icon.
    bool original_colors = false;
};

// The Leaderboards' rank medals (coin "primary", numeral "secondary") and the ineligible-result mark.
inline constexpr FileIconAsset kMedalCoin[] = {{"medal-1st.svg", 0.92f, "primary"}, {"medal-2nd.svg", 0.92f, "primary"},
                                               {"medal-3rd.svg", 0.92f, "primary"}};
inline constexpr FileIconAsset kMedalNumber[] = {{"medal-1st.svg", 0.92f, "secondary"}, {"medal-2nd.svg", 0.92f, "secondary"},
                                                 {"medal-3rd.svg", 0.92f, "secondary"}};
inline constexpr FileIconAsset kMedalRibbon{"medal.svg", 0.92f, "primary,secondary"};
inline constexpr FileIconAsset kIneligibleIcon{"ineligible.svg", 0.9f};

inline constexpr FileIconAsset kAppearanceIcon{"appearance.svg", 0.88f};
inline constexpr FileIconAsset kInventoryIcon{"inventory.svg", 0.88f};
inline constexpr FileIconAsset kBackIcon{"back.svg", 0.84f};
inline constexpr FileIconAsset kDownloadIcon{"download.svg", 0.88f};
inline constexpr FileIconAsset kWifiIcon{"wifi.svg", 0.88f};
inline constexpr FileIconAsset kAvatarIcon{"avatar.svg", 0.88f};

std::span<const PageIconAsset> PageIconAssets();
const PageIconAsset* FindPageIcon(PageId page);

// Square RGBA: white, with the artwork as alpha, so one image takes every sidebar colour; with original_colors the artwork
// as drawn. Empty on failure.
std::vector<uint8_t> RasterizeIcon(const uint8_t* svg, size_t size, float optical_scale, int pixels,
                                   const char* shapes = nullptr, bool original_colors = false);
std::vector<uint8_t> RenderFileIcon(const FileIconAsset& asset, int pixels);
std::vector<uint8_t> RenderPageIcon(PageId page, int pixels);

} // namespace dcp
