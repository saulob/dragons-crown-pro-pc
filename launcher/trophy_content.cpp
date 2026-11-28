#include "trophy_content.h"

#include <mutex>

#include "trophies/trophy_store.h"

namespace fs = std::filesystem;

namespace dcp {
namespace {

constexpr int kTrophyUser = 1;

} // namespace

TrophyPageContent LoadTrophyPage(const fs::path& app0, const fs::path& user_dir) {
    // The pack is extracted on first use: the Trophies page, the Leaderboards and the trophy sync never do it at once.
    static std::mutex loading;
    const std::lock_guard<std::mutex> lock(loading);
    TrophyPageContent content;
    if (app0.empty()) {
        return content;
    }
    content.key_configured = trophies::LoadTrophyKey(user_dir).has_value();
    const trophies::PackResult pack = trophies::PrepareTrophyPack(app0, user_dir);
    content.pack = pack.status;
    content.np_comm_id = pack.np_comm_id;
    content.state = TrophyPageState::kNoList;
    if (pack.np_comm_id.empty()) {
        return content;
    }
    trophies::TrophyStore store(trophies::TrophyDirectory(user_dir, pack.np_comm_id), pack.np_comm_id, kTrophyUser);
    store.Load();
    for (const auto& [id, time] : store.Unlocked()) content.unlocks.push_back({id, time});
    if (const std::optional<trophies::TrophySet> set = trophies::LoadTrophySet(user_dir, pack.np_comm_id)) {
        content.view = trophies::BuildTrophyView(*set, store);
        content.state = TrophyPageState::kList;
    } else {
        for (const auto& [id, time] : store.Unlocked()) {
            content.saved_unlocks.push_back({id, time});
        }
    }
    return content;
}

} // namespace dcp
