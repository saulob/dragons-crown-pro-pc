#include "character_sync.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <tuple>

#include "difficulty.h"
#include "net/crypto.h"
#include "save_data.h"
#include "save_discovery.h"
#include "character_integrity.h"

namespace dcp::character_sync {
namespace {

constexpr const char* kClassWire[] = {"fighter", "amazon", "elf", "dwarf", "sorceress", "wizard"};

const char* DifficultyWire(int raw) {
    switch (dcp_difficulty_of(raw)) {
    case DCP_DIFFICULTY_NORMAL: return "normal";
    case DCP_DIFFICULTY_HARD: return "hard";
    case DCP_DIFFICULTY_INFERNAL: return "infernal";
    case DCP_DIFFICULTY_ULTIMATE: return "ultimate";
    default: return nullptr;
    }
}

} // namespace

const char* ClassWire(int klass) {
    return klass >= 0 && klass < int(std::size(kClassWire)) ? kClassWire[klass] : nullptr;
}

std::optional<std::string> IdentityOf(std::span<const uint8_t, 18> bytes, int klass) {
    if (!ClassWire(klass)) return std::nullopt;
    std::array<uint8_t, 17> key{};
    std::copy_n(bytes.begin(), 6, key.begin());
    std::copy(bytes.begin() + 8, bytes.end(), key.begin() + 6);
    const auto all = [&](uint8_t v) { return std::all_of(key.begin(), key.end() - 1, [v](uint8_t b) { return b == v; }); };
    if (all(0) || all(0xCC)) return std::nullopt;
    key.back() = static_cast<uint8_t>(klass);
    const net::Digest digest = net::sha256(key.data(), key.size());
    return net::hex_encode(digest.data(), digest.size()).substr(0, 32);
}

namespace {

template <typename Visit>
void ForEachIdentified(std::span<const DiscoveredSave> saves, Visit visit) {
    for (const DiscoveredSave& save : saves) {
        if (!ProTitleInfo(save.title_id) || !save.error.empty() || !save.model.valid()) continue;
        for (const DataSlotView& slot : save.model.slots()) {
            for (const CharacterView& view : slot.characters) {
                if (!view.present) continue;
                const auto bytes = save.model.bytes().subspan(view.record_offset + kCharIdentity, kCharIdentityBytes);
                if (const auto id = IdentityOf(std::span<const uint8_t, kCharIdentityBytes>(bytes), int(view.klass)))
                    visit(save, view, *id);
            }
        }
    }
}

} // namespace

namespace {

using Roster = std::vector<std::tuple<std::string, std::string, int>>;

std::string HashId(const std::string& text) {
    const net::Digest digest = net::sha256(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    return net::hex_encode(digest.data(), digest.size()).substr(0, 32);
}

std::string SaveText(const DiscoveredSave& save) { return save.title_id + "|" + save.dir_name; }

Roster RosterOf(const DiscoveredSave& save) {
    Roster roster;
    if (!ProTitleInfo(save.title_id) || !save.error.empty() || !save.model.valid()) return roster;
    for (const DataSlotView& slot : save.model.slots()) {
        for (const CharacterView& view : slot.characters) {
            if (!view.present) continue;
            const auto bytes = save.model.bytes().subspan(view.record_offset + kCharIdentity, kCharIdentityBytes);
            const std::optional<std::string> native = IdentityOf(std::span<const uint8_t, kCharIdentityBytes>(bytes), int(view.klass));
            roster.emplace_back(native.value_or(std::string()), view.name, int(view.klass));
        }
    }
    std::sort(roster.begin(), roster.end());
    return roster;
}

} // namespace

bool SameCharacters(const DiscoveredSave& a, const DiscoveredSave& b) {
    const Roster first = RosterOf(a);
    return !first.empty() && first == RosterOf(b);
}

CharacterIds::CharacterIds(std::span<const DiscoveredSave> saves) {
    std::map<Roster, std::string> canonical;
    std::map<std::string, std::string> copies;
    for (const DiscoveredSave& save : saves) {
        if (!ProTitleInfo(save.title_id)) continue;
        const Roster roster = RosterOf(save);
        const std::string text = SaveText(save);
        if (roster.empty()) {
            copies[text] = text;
            continue;
        }
        const auto [it, added] = canonical.emplace(roster, text);
        copies[text] = it->second;
    }

    struct Group {
        std::string native, name, title_id, save_dir;
    };
    std::map<std::tuple<std::string, std::string, std::string>, Group> groups;
    for (const DiscoveredSave& save : saves) {
        if (!ProTitleInfo(save.title_id)) continue;
        for (const DataSlotView& slot : save.model.slots()) {
            for (const CharacterView& view : slot.characters) {
                if (!view.present) continue;
                const auto bytes = save.model.bytes().subspan(view.record_offset + kCharIdentity, kCharIdentityBytes);
                const auto native = IdentityOf(std::span<const uint8_t, kCharIdentityBytes>(bytes), int(view.klass));
                if (!native) continue;
                const std::string copy = copies[SaveText(save)];
                const auto [it, added] = groups.emplace(std::tuple(*native, view.name, copy),
                                                        Group{*native, view.name, save.title_id, save.dir_name});
                (void)it;
                (void)added;
            }
        }
    }

    std::map<std::string, std::vector<const Group*>> by_native;
    for (const auto& [key, group] : groups) by_native[group.native].push_back(&group);
    for (auto& [native, list] : by_native) {
        std::sort(list.begin(), list.end(), [](const Group* a, const Group* b) {
            return std::tie(a->name, a->title_id, a->save_dir) < std::tie(b->name, b->title_id, b->save_dir);
        });
        std::set<std::string> seen_names;
        for (size_t i = 0; i < list.size(); ++i) {
            const Group& group = *list[i];
            const bool first_with_name = seen_names.insert(group.name).second;
            std::string id;
            if (i == 0) id = native;
            else if (first_with_name) id = HashId("dcp-character|" + native + "|" + group.name);
            else id = HashId("dcp-character|" + native + "|" + group.name + "|" + group.title_id + "|" + group.save_dir);
            entries_.push_back({group.title_id, group.save_dir, group.native, group.name, std::move(id)});
        }
    }
}

std::string CharacterIds::Published(std::string_view title_id, std::string_view save_dir, const std::string& native,
                                    const std::string& name) const {
    for (const Entry& entry : entries_) {
        if (entry.title_id == title_id && entry.save_dir == save_dir && entry.native == native && entry.name == name)
            return entry.id;
    }
    return Published(native, name);
}

std::string CharacterIds::Published(const std::string& native, const std::string& name) const {
    std::string first;
    for (const Entry& entry : entries_) {
        if (entry.native != native || entry.name != name) continue;
        if (entry.id == native) return native;
        if (first.empty()) first = entry.id;
    }
    return first.empty() ? native : first;
}

Snapshot SnapshotOf(std::span<const DiscoveredSave> saves, const IntegrityOf& integrity_of) {
    const CharacterIds ids(saves);
    std::map<std::string, Character> by_id;
    std::optional<uint32_t> clean_gold, any_gold;
    int any_gold_integrity = -1;
    bool complete = true;
    for (const DiscoveredSave& save : saves) {
        if (!ProTitleInfo(save.title_id)) continue;
        if (!save.error.empty() || !save.model.valid()) {
            complete = false;
            continue;
        }
        const int integrity = integrity_of(save.title_id, save.dir_name, kSharedScope);
        for (const DataSlotView& slot : save.model.slots()) {
            bool holds = false;
            for (const CharacterView& view : slot.characters) {
                if (!view.present) continue;
                holds = true;
                const auto bytes = save.model.bytes().subspan(view.record_offset + kCharIdentity, kCharIdentityBytes);
                const auto native = IdentityOf(std::span<const uint8_t, kCharIdentityBytes>(bytes), int(view.klass));
                if (!native) continue;
                const std::string id = ids.Published(save.title_id, save.dir_name, *native, view.name);
                Character c{id, view.name, int(view.klass), SaveModel::DisplayedLevel(view.level_stored), view.difficulty,
                            integrity_of(save.title_id, save.dir_name, *native)};
                if (c.name.empty()) c.name = std::string(ClassName(view.klass));
                const auto [it, added] = by_id.emplace(id, c);
                if (added) continue;
                // Copies of one character (another container or title) share its integrity; the furthest copy is shown.
                const int integrity = MergeCharacterIntegrity(it->second.integrity, c.integrity);
                if (c.level > it->second.level) it->second = c;
                it->second.integrity = integrity;
            }
            if (!holds) continue;
            if (integrity == 0) clean_gold = std::max(clean_gold.value_or(0), slot.gold);
            if (!any_gold || slot.gold > *any_gold) {
                any_gold = slot.gold;
                any_gold_integrity = integrity;
            }
        }
    }
    Snapshot out;
    out.complete = complete;
    for (auto& [id, c] : by_id) out.characters.push_back(std::move(c));
    std::stable_sort(out.characters.begin(), out.characters.end(), [](const Character& a, const Character& b) {
        return a.level != b.level ? a.level > b.level : a.id < b.id;
    });
    if (out.characters.size() > kMaxCharacters) out.characters.resize(kMaxCharacters);
    if (clean_gold) {
        out.gold = std::min(*clean_gold, kMaxGold);
        out.gold_integrity = 0;
    } else if (any_gold) {
        out.gold = std::min(*any_gold, kMaxGold);
        out.gold_integrity = any_gold_integrity;
    }
    return out;
}

Snapshot ReadSnapshot(const std::filesystem::path& user_dir) {
    const std::vector<DiscoveredSave> saves = DiscoverSaves(user_dir, "");
    CharacterIntegrityReader reader(user_dir, saves);
    return SnapshotOf(saves, [&](std::string_view title_id, std::string_view save_dir, std::string_view scope) {
        return reader.Scope({std::string(title_id), std::string(save_dir)}, scope);
    });
}

net::Json BodyOf(const Snapshot& snapshot) {
    net::Json characters = net::Json::Array();
    for (const Character& c : snapshot.characters) {
        const char* klass = ClassWire(c.klass);
        if (!klass) continue;
        net::Json item = net::Json::Object();
        item.set("id", c.id);
        item.set("name", c.name);
        item.set("class", klass);
        item.set("level", c.level);
        if (const char* difficulty = DifficultyWire(c.difficulty)) item.set("difficulty", difficulty);
        if (c.integrity >= 0) item.set("integrity", c.integrity);
        characters.push(std::move(item));
    }
    net::Json body = net::Json::Object();
    body.set("format", kFormat);
    body.set("characters", std::move(characters));
    if (snapshot.gold) {
        net::Json gold = net::Json::Object();
        gold.set("amount", int64_t(*snapshot.gold));
        if (snapshot.gold_integrity >= 0) gold.set("integrity", snapshot.gold_integrity);
        body.set("gold", std::move(gold));
    }
    return body;
}

std::string Signature(const net::Json& body) {
    const std::string text = body.dump();
    const net::Digest digest = net::sha256(text.data(), text.size());
    return net::hex_encode(digest.data(), digest.size());
}

std::string ReadSent(const std::filesystem::path& user_dir, const std::string& account) {
    std::ifstream in(user_dir / kSentFile);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string who, signature;
        if (fields >> who >> signature && who == account) return signature;
    }
    return {};
}

bool WriteSent(const std::filesystem::path& user_dir, const std::string& account, const std::string& signature) {
    if (account.empty() || signature.empty()) return false;
    std::ofstream out(user_dir / kSentFile, std::ios::binary | std::ios::trunc);
    out << account << ' ' << signature << '\n';
    return bool(out);
}

std::string SavesStamp(const std::filesystem::path& user_dir) {
    std::error_code error;
    std::vector<std::string> parts;
    const std::filesystem::path root = user_dir / std::string(kSavedataFolder);
    for (auto it = std::filesystem::recursive_directory_iterator(root, error); !error && it != std::filesystem::end(it);
         it.increment(error)) {
        if (it->path().filename() != "SAVE0.DAT") continue;
        std::error_code e;
        const auto size = it->file_size(e);
        const auto ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(it->last_write_time(e).time_since_epoch());
        parts.push_back(it->path().generic_string() + ' ' + std::to_string(size) + ' ' + std::to_string(int64_t(ticks.count())));
    }
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (const std::string& part : parts) out += part + '\n';
    return out;
}

} // namespace dcp::character_sync
