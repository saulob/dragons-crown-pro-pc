#include "character_sync.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

#include "difficulty.h"
#include "net/crypto.h"
#include "save_data.h"
#include "save_discovery.h"
#include "save_integrity.h"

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

// The identity bytes the game compares (appearance_same_identity: 0..5 and 8..17) plus the class; nullopt for a record
// without one, which cannot be told apart from another.
std::optional<std::string> IdOf(const SaveModel& model, const CharacterView& c) {
    const std::span<const uint8_t> bytes = model.bytes().subspan(c.record_offset + kCharIdentity, kCharIdentityBytes);
    std::vector<uint8_t> key(bytes.begin(), bytes.begin() + 6);
    key.insert(key.end(), bytes.begin() + 8, bytes.end());
    const auto all = [&](uint8_t v) { return std::all_of(key.begin(), key.end(), [&](uint8_t b) { return b == v; }); };
    if (all(0) || all(0xCC)) return std::nullopt;
    key.push_back(uint8_t(c.klass));
    const net::Digest digest = net::sha256(key.data(), key.size());
    return net::hex_encode(digest.data(), digest.size()).substr(0, 32);
}

bool Better(const Character& a, const Character& b) {
    if ((a.integrity == 0) != (b.integrity == 0)) return a.integrity == 0;
    return a.level > b.level;
}

} // namespace

Snapshot SnapshotOf(std::span<const DiscoveredSave> saves, const IntegrityOf& integrity_of) {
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
        const std::optional<uint32_t> flags = integrity_of(save.title_id, save.dir_name);
        const int integrity = flags ? int(*flags & kIntegrityKnownBits) : -1;
        for (const DataSlotView& slot : save.model.slots()) {
            bool holds = false;
            for (const CharacterView& view : slot.characters) {
                if (!view.present) continue;
                holds = true;
                const std::optional<std::string> id = IdOf(save.model, view);
                if (!id) continue;
                Character c{*id, view.name, int(view.klass), SaveModel::DisplayedLevel(view.level_stored), view.difficulty, integrity};
                if (c.name.empty()) c.name = std::string(ClassName(view.klass));
                const auto [it, added] = by_id.emplace(*id, c);
                if (!added && Better(c, it->second)) it->second = c;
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
    return SnapshotOf(saves, [&](std::string_view title_id, std::string_view save_dir) {
        return SaveIntegrityFlags(user_dir, saves, title_id, save_dir);
    });
}

net::Json BodyOf(const Snapshot& snapshot) {
    net::Json characters = net::Json::Array();
    for (const Character& c : snapshot.characters) {
        if (c.klass < 0 || c.klass >= int(std::size(kClassWire))) continue;
        net::Json item = net::Json::Object();
        item.set("id", c.id);
        item.set("name", c.name);
        item.set("class", kClassWire[c.klass]);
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
