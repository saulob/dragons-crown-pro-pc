#pragma once

#include <functional>

#include "fighter_bare_head.h"
#include "game_texture.h"
#include "hood_style.h"

namespace dcp {

inline constexpr uint32_t kGeneratedWizardHood = 582;
inline constexpr int kWizardAtlasSize = 4096;

struct WizardHoodCoverage {
    size_t native_keys = 0;
    size_t generated_keys = 0;
    size_t empty_keys = 0;
};

std::optional<std::vector<uint8_t>> WizardModelWithHoods(std::span<const uint8_t> bytes, WizardHoodCoverage* coverage,
                                                        std::string* error);
std::optional<Mbs> WizardHoodDonor(std::span<const uint8_t> bytes);

struct WizardHoodTile {
    AtlasRect rect;
    std::vector<std::array<uint8_t, 4>> pixels;
};

using WizardHoodTexel = std::function<std::array<uint8_t, 4>(int, int)>;

std::vector<WizardHoodTile> DrawWizardHoodTiles(const Mbs& model, HoodStyle style, const WizardHoodTexel& sample,
                                               bool model_has_generated_layers, const Mbs* donor, const FtxSurface* surface);
const std::array<uint8_t, 4>* WizardHoodTexelAt(std::span<const WizardHoodTile> tiles, int x, int y);
bool IsWizardHoodTile(int x, int y);
bool MatchesWizardHoodAtlas(std::span<const uint8_t> pack, int preset);
bool WizardHoodAtlas(std::vector<uint8_t>& pack, const Mbs& native_model, HoodStyle style, bool model_has_generated_layers,
                     std::string* error);

} // namespace dcp
