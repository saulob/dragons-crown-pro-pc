// SPDX-License-Identifier: GPL-2.0-or-later
#include "game_settings_android.h"

#include <fstream>
#include <string>

#include "dcp_cheats.h"
#include "dcp_resolution.h"
#include "dcp_settings.h"

namespace {

namespace cheats = dcp::cheats;

void ReadCheats(const char* settings_file, DcpAndroidGameSettings* out) {
    std::ifstream in{settings_file};
    std::string experience = "1", damage_taken = "100", damage_multiplier = "1", movement, legacy_movement;
    bool has_movement = false;
    unsigned mask = 0;
    for (const cheats::CheatInfo& cheat : cheats::kCheats) {
        if (cheats::kCheatDefault) mask |= cheats::Bit(cheat.cheat);
    }
    for (std::string line; in && std::getline(in, line);) {
        std::string key, value;
        if (!DcpSettings::ParseLine(line, key, value)) continue;
        if (key == cheats::kExperienceMultiplierKey) experience = value;
        else if (key == cheats::kDamageTakenKey) damage_taken = value;
        else if (key == cheats::kDamageMultiplierKey) damage_multiplier = value;
        else if (key == cheats::kMovementSpeedKey) { movement = value; has_movement = true; }
        else if (key == cheats::kLegacyMovementSpeedKey) legacy_movement = value;
        for (const cheats::CheatInfo& cheat : cheats::kCheats) {
            if (key != cheat.key) continue;
            if (DcpSettings::ParseBool(value, cheats::kCheatDefault)) mask |= cheats::Bit(cheat.cheat);
            else mask &= ~cheats::Bit(cheat.cheat);
        }
    }
    out->cheat_mask = mask;
    out->experience_multiplier = cheats::ExperienceMultiplierFromSaved(experience);
    out->damage_taken = cheats::DamageTakenFromSaved(damage_taken);
    out->damage_multiplier = cheats::DamageMultiplierFromSaved(damage_multiplier);
    out->movement_speed = has_movement ? cheats::MovementSpeedFromSaved(movement)
                                       : cheats::MovementSpeedFromLegacy(legacy_movement);
}

} // namespace

extern "C" void dcp_android_game_settings_read(const char* settings_file, DcpAndroidGameSettings* out) {
    if (!out) return;
    *out = DcpAndroidGameSettings{};
    const std::string path = settings_file ? settings_file : "";
    DcpSettings::Values values;
    out->file_read = !path.empty() && DcpSettings::Read(path, values) ? 1 : 0;
    out->skip_intro = values.skip_intro.load() ? 1 : 0;
    out->japanese_menu_buttons = values.japanese_menu_buttons.load() ? 1 : 0;
    out->unlock_gallery = values.unlock_gallery.load() ? 1 : 0;
    out->ai_companion_cooking = values.ai_companion_cooking.load() ? 1 : 0;
    out->stop_cooking_timer = values.stop_cooking_timer.load() ? 1 : 0;
    out->boss_battle = values.enable_boss_battle.load() ? 1 : 0;
    out->true_ultrawide = values.true_ultrawide.load() ? 1 : 0;
    out->true_aspect_ratio = values.true_aspect_ratio.load() ? 1 : 0;
    out->skip_offers = (values.story_skip_offer.load() ? 1u : 0u) | (values.tutorial_skip_offer.load() ? 2u : 0u);
    out->endgame = (values.unlock_labyrinth.load() ? 1u : 0u) | (values.unlock_ultimate_tower.load() ? 2u : 0u);
    out->render_resolution = dcp_resolution_index(values.render_resolution.c_str());
    out->aspect_auto = dcp_aspect_is_auto(values.aspect_ratio.c_str());
    out->aspect_ratio = dcp_aspect_index(values.aspect_ratio.c_str());
    ReadCheats(path.c_str(), out);
}
