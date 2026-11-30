#include "hp_override_runtime.h"

#include <cstdio>
#include <cstring>

#include "game_files.h"
#include "appearance_runtime.h"
#include "character_sync.h"
#include "utf8.h"

namespace dcp {

std::vector<CharacterOverrideEntry> PlanCharacterOverrides(const CharacterOverrideStore& store,
                                                           const std::vector<DiscoveredSave>& saves,
                                                           std::string_view title_id, std::vector<std::string>& notes) {
    std::vector<CharacterOverrideEntry> result;
    const auto user = saves.empty() ? std::filesystem::path{} : character_sync::UserRootOfSave(saves.front().save0_path);
    const character_sync::CharacterIds ids(user, saves);
    if (!ids.ready()) return {};
    for (const DiscoveredSave& save : saves) {
        if (save.title_id != title_id || !save.model.valid()) continue;
        for (size_t data = 0; data < save.model.slots().size(); ++data) {
            for (const CharacterView& character : save.model.slots()[data].characters) {
                if (!character.present) continue;
                const auto identity = IdentityOf(save.model, character);
                const auto native = character_sync::IdentityOf(identity, int(character.klass));
                const auto owner = ids.Published(save, character);
                if (!native || owner.empty() || ids.Resolve(save.title_id, save.dir_name, *native) != owner) {
                    notes.push_back(save.title_id + "/" + save.dir_name + ": ambiguous override owner");
                    continue;
                }
                const CustomKey key{save.title_id, save.dir_name, int(data), character.slot, character.klass};
                const auto override = store.Find(key, owner, ids.PermitsLegacy(save, character));
                if (!override || !override->Any() || !override->OwnedBy(identity, character)) continue;
                CharacterOverrideEntry item{};
                item.klass = uint8_t(key.klass);
                item.present = override->present;
                item.max_hp = override->max_hp;
                item.strength = override->strength;
                item.dexterity = override->dexterity;
                item.constitution = override->constitution;
                item.intelligence = override->intelligence;
                item.magic_resistance = override->magic_resistance;
                item.luck = override->luck;
                std::memcpy(item.identity, identity.data(), identity.size());
                std::snprintf(item.title_id, sizeof(item.title_id), "%s", key.title_id.c_str());
                std::snprintf(item.save_dir, sizeof(item.save_dir), "%s", key.save_dir.c_str());
                result.push_back(item);
            }
        }
    }
    return result;
}

} // namespace dcp

extern "C" size_t dcp_character_overrides(const char* image_dir, const char* user_dir,
                                          const CharacterOverrideEntry** entries, char* message, size_t message_size) {
    using namespace dcp;
    static std::vector<CharacterOverrideEntry> retained;
    retained.clear();
    if (entries) *entries = nullptr;
    if (message && message_size) *message = '\0';
    const GameBuild* build = BuildOfImageDir(image_dir);
    if (!build || !user_dir) return 0;
    const std::filesystem::path user = PathFromUtf8(user_dir);
    CharacterOverrideStore store(CharacterOverrideStorePath(user));
    std::vector<std::string> notes;
    if (store.Load()) {
        retained = PlanCharacterOverrides(store, DiscoverSaves(user, build->title_id), build->title_id, notes);
    } else {
        notes.push_back(store.error());
    }
    if (message && message_size) {
        std::string text;
        for (const std::string& note : notes) text += (text.empty() ? "" : "; ") + note;
        std::snprintf(message, message_size, "%s", text.c_str());
    }
    if (entries && !retained.empty()) *entries = retained.data();
    return retained.size();
}
