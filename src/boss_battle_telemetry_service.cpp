// Share Boss Battle Statistics and the Leaderboards in the game process: the sender over the lobby
// (boss_battle_telemetry_sender.h) and the game's answers to the telemetry probes. The same identity as Online Play, on a
// sign-in that is never online.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>

#include "appearance_hooks.h"
#include "boss_battle.h"
#include "boss_battle_online.h"
#include "boss_battle_telemetry.h"
#include "boss_battle_telemetry_sender.h"
#include "character_integrity.h"
#include "character_sync.h"
#include "combat_hooks.h"
#include "combat_records.h"
#include "combat_remote.h"
#include "dcp_cheats.h"
#include "dcp_party.h"
#include "net/identity.h"
#include "net/lobby_link.h"
#include "net/online_version.h"
#include "online_settings.h"
#include "runtime_cheats.h"
#include "runtime_integrity.h"
#include "runtime_online.h"
#include "save_discovery.h"
#include "settings.h"
#include "trophies/trophy_runtime.h"
#include "utf8.h"

namespace {

using namespace dcp;
using boss_telemetry::Delivery;

int CheatsActive() {
    for (size_t cheat = 0; cheat < cheats::kCheatCount; ++cheat)
        if (runtime_cheat_enabled(int(cheat))) return 1;
    return runtime_cheat_experience_multiplier() != cheats::kExperienceMultiplierOff ||
           runtime_cheat_damage_multiplier() != cheats::kDamageMultiplierOff ||
           runtime_cheat_damage_taken() != cheats::kDamageTakenOff ||
           runtime_cheat_movement_speed() != cheats::kMovementSpeedOff;
}

// Only the cheat hooks see which local seat a player holds; without them a seat beyond Player 1 cannot be told apart.
int SeatHuman(int slot) {
    if (slot == 0) return 1;
    return runtime_cheats_available() ? runtime_cheat_slot_human(slot) : -1;
}

// The local player is party slot 0 offline and the room's own slot online, as the Discord presence reads it.
int LocalCharacterIntegrity();

int LocalPlayer(int* class_index, int* level) {
    const int slot = runtime_online_active() ? online::room_view().slot : 0;
    const int64_t now = party::NowMs();
    const party::UnitTable& units = party::SharedUnits();
    const std::optional<uint8_t> klass = units.ClassAt(slot, now);
    if (!klass) return 0;
    *class_index = *klass;
    *level = units.LevelAt(slot, now).value_or(0);
    return 1;
}

std::weak_ptr<boss_telemetry::Sender> g_trophy_sender;

void OnTrophyEarned(const char* np, int32_t id, int32_t grade) {
    const std::shared_ptr<boss_telemetry::Sender> sender = g_trophy_sender.lock();
    if (!sender || !np) return;
    const unsigned flags = CheatsActive() ? BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE : 0;
    sender->Publish(boss_telemetry::TrophyJson(boss_telemetry::NewEventId(), np, id, grade, LocalCharacterIntegrity(), flags,
                                               sender->version()));
    std::printf("Boss Battle Telemetry: trophy %d queued for the Leaderboards\n", id);
}

struct CharacterUpdate {
    net::Json body;
    std::string signature;
};

// What the lobby has not accepted yet; nullopt when it is up to date or a save cannot be read now.
std::optional<CharacterUpdate> PendingCharacters(const std::filesystem::path& dir, const std::string& account, bool* complete) {
    *complete = false;
    if (runtime_integrity_unwritten()) return std::nullopt;
    const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(dir);
    *complete = snapshot.complete;
    if (!snapshot.complete || snapshot.characters.empty()) return std::nullopt;
    CharacterUpdate update{character_sync::BodyOf(snapshot), {}};
    update.signature = character_sync::Signature(update.body);
    if (character_sync::ReadSent(dir, account) == update.signature) return std::nullopt;
    return update;
}

// "ok", or why the lobby did not take them.
std::string SendCharacters(net::LobbySession& session, const std::filesystem::path& dir, const std::string& account,
                           const CharacterUpdate& update) {
    std::string code;
    const std::optional<net::Json> answer = session.call("leaderboards.characters", update.body, &code);
    if (!answer) {
        std::printf("Leaderboards: characters not synced (%s)\n", code.c_str());
        return code;
    }
    std::printf("Leaderboards: characters synced from the game, %lld character(s)\n", (long long)(*answer)["characters"].as_int());
    if (!character_sync::WriteSent(dir, account, update.signature))
        std::puts("Leaderboards: the lobby accepted the characters but this PC could not record it; they are sent again later");
    return "ok";
}

// The characters and Gold Held of the saves, sent while the game runs (also with the launcher hidden): every minute the
// save files are checked, read once they have stayed unchanged for a minute, and sent when the body differs from what
// the lobby last accepted.
void SyncCharactersForever(std::filesystem::path dir, std::string url, net::Json hello, std::string account) {
    std::string seen, done;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(60));
        const std::string stamp = character_sync::SavesStamp(dir);
        if (stamp != seen) {
            seen = stamp;
            continue;
        }
        if (stamp == done) continue;
        bool complete = false;
        const std::optional<CharacterUpdate> update = PendingCharacters(dir, account, &complete);
        if (!complete) continue;
        if (!update) {
            done = stamp;
            continue;
        }
        net::LobbySession session;
        net::Json reply;
        std::string error;
        if (!session.open(url, hello, &reply, &error)) {
            std::printf("Leaderboards: characters not synced (%s)\n", error.c_str());
            continue;
        }
        const int64_t format = reply["capabilities"]["leaderboards"].as_int();
        const std::string code = format >= 6 ? SendCharacters(session, dir, account, *update) : std::string();
        session.close();
        if (format < 6) {
            std::printf("Leaderboards: characters not synced (lobby %s has leaderboards capability %lld, needs 6)\n", url.c_str(),
                        (long long)format);
            done = stamp;
            continue;
        }
        if (code == "ok" || code == "bad_request" || code == "not_participating") done = stamp;
    }
}

Delivery Send(const std::string& url, const net::Json& hello, const std::vector<net::Json>& events) {
    Delivery out;
    net::LobbySession session;
    net::Json reply;
    if (!session.open(url, hello, &reply, &out.error)) return out;
    // A lobby without leaderboards would count a leaderboards-only result as a shared statistic: it waits instead.
    const bool leaderboards = reply["capabilities"]["leaderboards"].as_int() >= 1;
    net::Json list = net::Json::Array();
    for (const net::Json& event : events)
        if (leaderboards || event["share"].as_bool()) list.push(event);
    if (reply["capabilities"]["boss_telemetry"].as_int() < 1 || list.items().empty()) {
        session.close();
        out.kind = Delivery::Kind::kUnsupported;
        return out;
    }
    net::Json body = net::Json::Object();
    body.set("events", std::move(list));
    std::string code;
    const std::optional<net::Json> answer = session.call("boss.report", std::move(body), &code);
    session.close();
    if (!answer) {
        out.kind = code == "limit" ? Delivery::Kind::kLimited : Delivery::Kind::kFailed;
        out.error = "the lobby answered " + code;
        return out;
    }
    out.kind = Delivery::Kind::kAnswered;
    for (const net::Json& result : (*answer)["results"].items())
        if (result["id"].is_string())
            out.results.push_back({result["id"].as_string(), result["status"].as_string(), result["reason"].as_string()});
    return out;
}

constexpr char kCombatQueueFile[] = "combat_statistics_pending.dat";

struct FighterRecord {
    std::array<uint8_t, APPEARANCE_IDENTITY_BYTES> identity{};
    int klass = -1, seat = -1;
    combat::Totals totals{};
    std::string published;
    bool conflicting_identity = false;
};

constexpr size_t kDiscards = size_t(combat::Discard::kCount);
constexpr int64_t kSnapshotMs = 15'000;
constexpr int64_t kCheckpointMs = 5'000;

// One stage of play, solo, local co-op or online: it opens on the first frame of a stage and closes at the stage's end
// (cleared, game over or left), in town or at the title. This PC counts its own human seats only.
struct Adventure {
    std::array<FighterRecord, party::kSlots> characters{};
    std::array<FighterRecord, party::kSlots> remote_characters{};
    std::array<uint64_t, kDiscards> discarded{};
    uint64_t seats = 0, overflow = 0;
    std::string id;
    int64_t next_snapshot = 0, next_checkpoint = 0, next_remote = 0;
    unsigned cheat_epoch = 0;
    std::string campaign;      // character_sync::Campaign::generation
    uint32_t last_seconds = 0; // the campaign's play time at the last total
    int round = -1;
    bool open = false, publishing = false, cheats = false, remote = false, incomplete = false, boss_battle = false;
    bool recorded = false, changed = false, unsaved = false;
    bool checkpointed = false;
    unsigned checkpoint_marks = 0;
    bool guest = false, remote_known = false, remote_seat_warned = false, remote_confirmed = false;
    uint16_t remote_owner = 0;
    uint8_t remote_key[8] = {};
    CombatRemoteSnapshot remote_last{};
    bool remote_last_known = false;
    CombatRemoteSnapshot remote_sent{};
    bool remote_sent_known = false;
};

Adventure g_adventure;
void ClearRemoteInbox();
std::atomic<unsigned> g_combat_cheat_epoch;
std::atomic<unsigned> g_integrity_marks{1};

} // namespace
extern "C" unsigned runtime_savedata_campaign_marker(void); // runtime.h
extern "C" unsigned runtime_savedata_campaign(char* title, size_t title_size, char* dir, size_t dir_size);
extern "C" const char* runtime_file_user_dir(void);
namespace {

// Reading an integrity scans the saves, too slow for the game thread's checkpoints and the lobby pump: values are kept until
// a cheat is used, the game saves, another save is mounted, or the files change (the launcher marks from another process),
// looked at every kIntegrityTtlMs. One that could not be told is read again then.
constexpr int64_t kIntegrityTtlMs = 30000;
std::string FilesStamp() {
    const char* user = runtime_file_user_dir();
    return user ? character_sync::SavesStamp(PathFromUtf8(user)) : std::string();
}
struct IntegrityCache {
    std::mutex mutex;
    unsigned save = 0, marks = 0;
    int64_t expires = 0;
    std::string files;
    std::map<std::string, int> flags;
};
IntegrityCache g_integrity_cache;

// A character's integrity (32 hex id), or the save's when `id` is empty.
int Integrity(const std::string& id) {
    const unsigned save = runtime_savedata_campaign_marker();
    const unsigned marks = g_integrity_marks.load(std::memory_order_relaxed);
    const int64_t now = party::NowMs();
    IntegrityCache& cache = g_integrity_cache;
    {
        std::lock_guard<std::mutex> hold(cache.mutex);
        if (cache.save != save || cache.marks != marks || now >= cache.expires) {
            std::string files = FilesStamp();
            if (cache.save != save || cache.marks != marks || cache.files != files) cache.flags.clear();
            std::erase_if(cache.flags, [](const auto& known) { return known.second < 0; });
            cache.save = save;
            cache.marks = marks;
            cache.files = std::move(files);
            cache.expires = now + kIntegrityTtlMs;
        }
        if (const auto known = cache.flags.find(id); known != cache.flags.end()) return known->second;
    }
    const int flags = id.empty() ? runtime_integrity_session_flags() : runtime_integrity_character_flags(id.c_str());
    std::lock_guard<std::mutex> hold(cache.mutex);
    if (cache.save == save && cache.marks == marks) cache.flags[id] = flags;
    return flags;
}
// Changes when another campaign begins or the game saves: an unsaved character can be named only from then on.
std::atomic<unsigned> g_identity_epoch{1};
std::atomic<uint32_t> g_campaign_seconds;

// Only a character the campaign being played has saved is named.
character_sync::RuntimeIdentity ResolveCombatIdentity(const std::string& native) {
    static std::mutex mutex;
    static unsigned save = 0, epoch = 0;
    static int64_t expires = 0;
    static std::string files;
    static std::map<std::string, character_sync::RuntimeIdentity> known;
    static std::set<std::string> reported;
    const unsigned mounted = runtime_savedata_campaign_marker(), current = g_identity_epoch.load();
    const int64_t now = party::NowMs();
    if (character_sync::LiveGeneration().empty()) return {};
    {
        std::lock_guard<std::mutex> hold(mutex);
        if (save != mounted || epoch != current || now >= expires) {
            std::string seen = FilesStamp();
            if (save != mounted || epoch != current || files != seen) known.clear();
            std::erase_if(known, [](const auto& entry) { return entry.second.id.empty(); });
            save = mounted, epoch = current, files = std::move(seen), expires = now + kIntegrityTtlMs;
        }
        if (const auto found = known.find(native); found != known.end()) return found->second;
    }
    char title[16], dir[33];
    character_sync::RuntimeIdentity published;
    const char* user = runtime_file_user_dir();
    if (user && runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir)))
        published = character_sync::ResolveRuntimeIdentity(PathFromUtf8(user), title, dir, native);
    std::lock_guard<std::mutex> hold(mutex);
    if (save != mounted || epoch != current || runtime_savedata_campaign_marker() != mounted || g_identity_epoch.load() != current)
        return {};
    known[native] = published;
    if (published.id.empty() && reported.insert(native).second)
        std::printf("Combat Statistics: character %.8s not identified (%s)\n", native.c_str(),
                    published.ambiguous ? "two characters of the save share its game identity" : "not in the saved file yet");
    else if (!published.id.empty() && reported.erase(native))
        std::printf("Combat Statistics: character %.8s identified as %.9s\n", native.c_str(), published.id.c_str());
    return published;
}

std::filesystem::path g_combat_dir, g_stage_dir;
boss_telemetry::Sender* g_combat_sender = nullptr;
bool g_online_combat = false;

FighterRecord* RecordIn(std::array<FighterRecord, party::kSlots>& records, const combat::Fighter& fighter) {
    FighterRecord* empty = nullptr;
    for (auto& current : records) {
        // A seat is one character for the adventure; another seat with the same identity bytes is another character.
        if (current.seat == fighter.slot && current.klass == fighter.klass &&
            appearance_same_identity(current.identity.data(), fighter.identity.data()))
            return &current;
        if (!empty && current.klass < 0) empty = &current;
    }
    if (empty) {
        empty->klass = fighter.klass;
        empty->seat = fighter.slot;
        empty->identity = fighter.identity;
        for (const combat::Metric metric : combat::kMetrics) combat::At(empty->totals, metric) = 0;
    }
    return empty;
}

FighterRecord* RecordOf(Adventure& run, const combat::Fighter& fighter) {
    return RecordIn(run.characters, fighter);
}

FighterRecord* RemoteRecordOf(Adventure& run, const combat::Fighter& fighter) {
    return RecordIn(run.remote_characters, fighter);
}

// One adventure adds at most kBatchLimit to a metric; past it the adventure is left out of every record.
void Add(Adventure& run, const combat::Fighter& fighter, combat::Metric metric, int64_t amount) {
    FighterRecord* record = RecordOf(run, fighter);
    if (!record) {
        ++run.overflow;
        run.incomplete = true;
        return;
    }
    int64_t& value = *combat::At(record->totals, metric);
    const int64_t next = combat::IsMaximum(metric) ? std::max(value, amount) : value + amount;
    if (next > combat::kBatchLimit) {
        ++run.overflow;
        run.incomplete = true;
        return;
    }
    value = next;
    run.last_seconds = g_campaign_seconds.load(std::memory_order_relaxed);
    run.recorded = run.changed = run.unsaved = true;
}

// A guest's hit the host applied: the host keeps it for that guest's character and sends it to the guest, never into the
// host's own records.
void AddRemote(Adventure& run, const combat::Fighter& fighter, combat::Metric metric, int64_t amount) {
    FighterRecord* record = RemoteRecordOf(run, fighter);
    if (!record) return;
    int64_t& value = *combat::At(record->totals, metric);
    const int64_t next = combat::IsMaximum(metric) ? std::max(value, amount) : value + amount;
    if (next > combat::kBatchLimit) return;
    value = next;
}

void ObserveCombatHealth(uint64_t unit, int32_t after, uint64_t frame) {
    Adventure& run = g_adventure;
    if (!run.seats) return;
    const combat::HealthWrite write = combat::InspectHealthWrite(run.seats, unit, after, frame);
    if (write.discard != combat::Discard::kNone) {
        ++run.discarded[size_t(write.discard)];
        run.incomplete |= write.discard == combat::Discard::kUnknownFighter;
    }
    if (write.taken) Add(run, write.victim, combat::Metric::kDamageTaken, write.taken);
    if (!write.dealt) return;
    if (write.attacker.status == combat::Fighter::Status::kRemote) {
        AddRemote(run, write.attacker, combat::Metric::kTotalDamage, write.dealt);
        AddRemote(run, write.attacker, combat::Metric::kHighestHit, write.dealt);
        if (write.critical) AddRemote(run, write.attacker, combat::Metric::kCriticalHits, 1);
        if (write.defeated) AddRemote(run, write.attacker, combat::Metric::kEnemiesDefeated, 1);
        return;
    }
    Add(run, write.attacker, combat::Metric::kTotalDamage, write.dealt);
    Add(run, write.attacker, combat::Metric::kHighestHit, write.dealt);
    if (write.critical) Add(run, write.attacker, combat::Metric::kCriticalHits, 1);
    if (write.defeated) Add(run, write.attacker, combat::Metric::kEnemiesDefeated, 1);
}

const char* ModeOf(const Adventure& run) {
    if (run.remote) return run.boss_battle ? "Boss Battle online" : "online";
    if (run.boss_battle) return "Boss Battle";
    return combat::LocalSeats(run.seats) > 1 ? "local co-op" : "solo";
}

const char* RoleOf(const Adventure& run) {
    if (!run.remote) return "this PC";
    return run.guest ? "guest" : "host";
}

combat::Adventure EligibilityOf(const Adventure& run) {
    combat::Adventure adventure;
    adventure.publishing = run.publishing && g_combat_sender;
    adventure.incomplete = run.incomplete;
    adventure.remote_incomplete = run.remote && run.guest && !run.remote_confirmed;
    adventure.cheats_now = run.cheats || CheatsActive();
    adventure.cheat_epoch_start = run.cheat_epoch;
    adventure.cheat_epoch_end = g_combat_cheat_epoch.load(std::memory_order_relaxed);
    return adventure;
}

std::string Amount(const std::optional<int64_t>& value) {
    return value ? std::to_string(*value) : "-";
}

void LogTotals(const Adventure& run) {
    std::string discarded;
    for (size_t i = 1; i < kDiscards; ++i) {
        if (!run.discarded[i]) continue;
        discarded += std::string(discarded.empty() ? "" : ", ") + combat::DiscardName(combat::Discard(i)) + " " +
                     std::to_string(run.discarded[i]);
    }
    std::printf("Combat Statistics:   mode %s (%s), hits not credited: %s\n", ModeOf(run), RoleOf(run),
                discarded.empty() ? "none" : discarded.c_str());
    for (const auto& character : run.characters) {
        if (character.klass < 0) continue;
        const auto native = character_sync::IdentityOf(character.identity, character.klass);
        const std::string published = native ? ResolveCombatIdentity(*native).id : std::string();
        const auto id = published.empty() ? std::nullopt : std::optional<std::string>(published);
        const auto& t = character.totals;
        std::printf("Combat Statistics:   %s %.8s (seat %d, integrity %s): total_damage=%s highest_hit=%s enemies_defeated=%s "
                    "critical_hits=%s damage_taken=%s\n",
                    character_sync::ClassWire(character.klass), id ? id->c_str() : "unknown", character.seat,
                    combat::IntegrityText(id ? Integrity(*id) : -1).c_str(),
                    Amount(combat::At(t, combat::Metric::kTotalDamage)).c_str(),
                    Amount(combat::At(t, combat::Metric::kHighestHit)).c_str(),
                    Amount(combat::At(t, combat::Metric::kEnemiesDefeated)).c_str(),
                    Amount(combat::At(t, combat::Metric::kCriticalHits)).c_str(),
                    Amount(combat::At(t, combat::Metric::kDamageTaken)).c_str());
    }
    for (const auto& character : run.remote_characters) {
        if (character.klass < 0) continue;
        const auto native = character_sync::IdentityOf(character.identity, character.klass);
        const auto& t = character.totals;
        std::printf("Combat Statistics:   remote %s %.8s (seat %d): total_damage=%s highest_hit=%s enemies_defeated=%s "
                    "critical_hits=%s\n",
                    character_sync::ClassWire(character.klass), native ? native->c_str() : "unknown", character.seat,
                    Amount(combat::At(t, combat::Metric::kTotalDamage)).c_str(),
                    Amount(combat::At(t, combat::Metric::kHighestHit)).c_str(),
                    Amount(combat::At(t, combat::Metric::kEnemiesDefeated)).c_str(),
                    Amount(combat::At(t, combat::Metric::kCriticalHits)).c_str());
    }
}

std::vector<combat::Record> RecordsOf(Adventure& run) {
    std::vector<combat::Record> candidates;
    for (auto& character : run.characters) {
        if (character.klass < 0 || character.conflicting_identity) continue;
        const auto native = character_sync::IdentityOf(character.identity, character.klass);
        if (!native) continue;
        const auto identity = ResolveCombatIdentity(*native);
        const auto owner = combat::OwnerOfTotals(character.published, identity);
        character.conflicting_identity = owner == combat::TotalsOwner::kConflicting;
        if (owner != combat::TotalsOwner::kNamed) continue;
        character.published = identity.id;
        candidates.push_back({identity.id, character.klass, character.totals});
    }
    return combat::DistinctResolvedRecords(candidates);
}

// The characters of `records` that may rank now: the interval is clean and each one's own integrity is.
std::vector<combat::Record> RankedOf(const Adventure& run, const std::vector<combat::Record>& records,
                                     std::vector<std::string>* reasons = nullptr) {
    std::vector<combat::Record> ranked;
    const char* interval = combat::IneligibleReason(EligibilityOf(run));
    for (const combat::Record& record : records) {
        const char* reason = interval ? interval : combat::CharacterIneligibleReason(Integrity(record.id));
        if (reasons) reasons->push_back(record.id.substr(0, 8) + ": " + (reason ? std::string("not eligible (") + reason + ")" : "eligible"));
        if (!reason) ranked.push_back(record);
    }
    return ranked;
}

void Publish(const std::string& adventure, const std::vector<combat::Record>& ranked) {
    if (ranked.empty() || !g_combat_sender) return;
    auto batch = combat::BatchOf(ranked, adventure);
    std::printf("Combat Statistics: batch %.8s queued (%zu character(s))\n", adventure.c_str(), ranked.size());
    g_combat_sender->Publish(std::move(batch));
}

// The open adventure's checkpoint as last written, for the cheat hooks: a cheat used takes back its eligible characters at
// once, so a game that dies before the next checkpoint never ranks them.
struct OpenCheckpoint {
    std::mutex mutex;
    std::string adventure;
    bool eligible = false;
};
OpenCheckpoint g_checkpoint;

void RevokeCheckpoint() {
    std::lock_guard<std::mutex> hold(g_checkpoint.mutex);
    if (!g_checkpoint.eligible) return;
    if (!combat::RevokeOpenAdventure(g_combat_dir, g_checkpoint.adventure)) return;
    g_checkpoint.eligible = false;
    std::printf("Combat Statistics: adventure %.8s is no longer eligible; its checkpoint ranks no character\n",
                g_checkpoint.adventure.c_str());
}

void ClearCheckpoint(Adventure& run) {
    std::lock_guard<std::mutex> hold(g_checkpoint.mutex);
    combat::ClearOpenAdventure(g_combat_dir);
    g_checkpoint.adventure.clear();
    g_checkpoint.eligible = false;
    run.checkpointed = false;
}

// The game closes through _exit on every path, so no exit handler can save an adventure in progress: a checkpoint does.
// It is written again at once when a character's integrity changed.
void Checkpoint(Adventure& run) {
    if (run.incomplete) {
        if (run.checkpointed) ClearCheckpoint(run);
        return;
    }
    const int64_t now = party::NowMs();
    const unsigned marks = g_integrity_marks.load(std::memory_order_relaxed);
    const bool remark = run.checkpointed && marks != run.checkpoint_marks;
    if (!remark && (!run.unsaved || now < run.next_checkpoint)) return;
    run.unsaved = false;
    run.next_checkpoint = now + kCheckpointMs;
    run.checkpoint_marks = marks;
    const auto records = RecordsOf(run);
    if (records.empty()) {
        if (run.checkpointed) ClearCheckpoint(run);
        return;
    }
    std::vector<std::string> eligible;
    for (const combat::Record& record : RankedOf(run, records)) eligible.push_back(record.id);
    std::lock_guard<std::mutex> hold(g_checkpoint.mutex);
    // A cheat used since the verdict above revokes this write; RankedOf read the epoch before it.
    const bool clean = !combat::IneligibleReason(EligibilityOf(run));
    if (!clean) eligible.clear();
    if (!combat::SaveOpenAdventure(g_combat_dir, run.id, records, eligible)) return;
    run.checkpointed = true;
    g_checkpoint.adventure = run.id;
    g_checkpoint.eligible = !eligible.empty();
}

// Saved locally whatever the characters' integrity; each character ranks on its own. The batch id is the adventure's, so a
// checkpoint recovered later or a retry is accepted once.
void PublishRemote(Adventure& run, bool final);

void ResolveWaitingCombat(bool ended) {
    const auto resolved = combat::ResolveWaitingTotals(g_combat_dir, ended);
    if (resolved.empty()) return;
    for (const combat::ResolvedTotals& totals : resolved) {
        std::printf("Combat Statistics: adventure %.8s belongs to character %.8s, saved now%s\n", totals.adventure.c_str(),
                    totals.record.id.c_str(), totals.eligible ? "" : "; not eligible");
        if (totals.eligible) Publish(totals.adventure, {totals.record});
    }
    if (!combat::ForgetWaitingTotals(g_combat_dir, resolved))
        std::puts("Combat Statistics: the resolved totals could not be removed; they are checked again later and count once");
}

std::weak_ptr<boss_telemetry::Sender> g_stage_sender;
std::string g_stage_account;
std::unique_ptr<combat::StageKeeper> g_stage_keeper;

void ResolveWaitingStages(bool ended) {
    const std::shared_ptr<boss_telemetry::Sender> sender = g_stage_sender.lock();
    if (!sender) return;
    for (const BossBattleTelemetryStage& stage : g_stage_keeper->Retry(false)) sender->PublishStage(stage);
    const combat::ResolvedStages resolved = combat::ResolveWaitingStages(g_stage_dir, g_stage_account, ended);
    for (const BossBattleTelemetryStage& stage : resolved.named) {
        std::printf("Boss Battle Telemetry: stage %.8s belongs to a saved character now (integrity %s)\n", stage.id,
                    combat::IntegrityText(stage.save_integrity).c_str());
        sender->PublishStage(stage);
    }
    for (const BossBattleTelemetryStage& stage : resolved.unnamed) {
        std::printf("Boss Battle Telemetry: stage %.8s has no saved character; it is sent without one and does not rank\n", stage.id);
        sender->PublishStage(stage);
    }
    if (resolved.empty()) return;
    if (!sender->Settle()) {
        std::puts("Boss Battle Telemetry: the resolved stage results could not be queued; they stay waiting");
        return;
    }
    if (!combat::ForgetWaitingStages(g_stage_dir, resolved))
        std::puts("Boss Battle Telemetry: the resolved stage results could not be removed; they are sent again later and count once");
}

// The totals of characters the campaign's save does not name yet; returns how many were kept.
int KeepUnsavedTotals(const Adventure& run, const std::vector<combat::Record>& records) {
    auto campaign = character_sync::KnownCampaign(run.campaign);
    char title[16], dir[33];
    if (!campaign || run.incomplete || !runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir))) return 0;
    campaign->play_time = run.last_seconds;
    const bool eligible = !combat::IneligibleReason(EligibilityOf(run));
    int kept = 0;
    for (const FighterRecord& character : run.characters) {
        if (character.klass < 0 || character.conflicting_identity) continue;
        if (!character.published.empty() && std::ranges::find(records, character.published, &combat::Record::id) != records.end()) continue;
        const auto native = character_sync::IdentityOf(character.identity, character.klass);
        if (!native || combat::OwnerOfTotals(character.published, ResolveCombatIdentity(*native)) != combat::TotalsOwner::kWaiting) continue;
        if (std::ranges::none_of(character.totals, [](const auto& value) { return value.value_or(0) > 0; })) continue;
        const bool written = combat::KeepWaitingTotals(g_combat_dir, {boss_telemetry::NewEventId(), title, dir, *native, character.klass,
                                                                     character.totals, eligible, *campaign});
        std::printf("Combat Statistics: %s %.8s is not named by the save yet; its totals %s\n",
                    character_sync::ClassWire(character.klass), native->c_str(),
                    written ? "wait for the game's next save" : "could not be kept");
        kept += written;
    }
    return kept;
}

void FinishCombat(Adventure& run, const char* how) {
    PublishRemote(run, true);
    if (run.remote && run.guest && !run.remote_confirmed)
        std::puts("Combat Statistics: remote results unavailable; the host did not send them");
    if (!run.recorded && !run.overflow) return;
    const std::vector<combat::Record> records = RecordsOf(run);
    const int kept = KeepUnsavedTotals(run, records);
    const auto unresolved = std::ranges::count_if(run.characters, [](const FighterRecord& fighter) { return fighter.klass >= 0; })
                            - std::ptrdiff_t(records.size()) - kept;
    if (unresolved) std::printf("Combat Statistics: %td character(s) without a unique identity; their totals were skipped\n", unresolved);
    std::vector<std::string> reasons;
    const std::vector<combat::Record> ranked = RankedOf(run, records, &reasons);
    std::string verdicts;
    for (const std::string& reason : reasons) verdicts += (verdicts.empty() ? "" : "; ") + reason;
    std::printf("Combat Statistics: adventure ended: %s; competitive: %s\n", how, verdicts.empty() ? "nothing to rank" : verdicts.c_str());
    LogTotals(run);
    if (run.incomplete || records.empty()) {
        ClearCheckpoint(run);
        std::puts(kept ? "Combat Statistics: the adventure is recorded once the save names its characters"
                       : "Combat Statistics: incomplete adventure, kept out of the local and competitive records");
        return;
    }
    const combat::Saved saved = combat::AddLocalRecords(g_combat_dir, records, run.id);
    if (saved == combat::Saved::kFailed) {
        std::puts("Combat Statistics: local record could not be saved; the checkpoint is kept for the next start");
        return;
    }
    ClearCheckpoint(run);
    std::puts(saved == combat::Saved::kSaved ? "Combat Statistics: local record saved" : "Combat Statistics: local record already saved");
    if (saved == combat::Saved::kSaved) Publish(run.id, ranked);
}

void OpenAdventure(Adventure& run, int round) {
    ClearRemoteInbox();
    run = {};
    run.open = true;
    run.id = boss_telemetry::NewEventId();
    run.round = round;
    run.campaign = character_sync::LiveGeneration();
    run.cheat_epoch = g_combat_cheat_epoch.load(std::memory_order_relaxed);
    run.publishing = g_combat_sender != nullptr;
    run.cheats = CheatsActive() != 0;
    const online::RoomView room = g_online_combat ? online::room_view() : online::RoomView{};
    run.remote = g_online_combat && room.members > 1;
    run.guest = run.remote && room.slot != 0;
    run.remote_owner = room.owner;
}

void Snapshot(Adventure& run) {
    const int64_t now = party::NowMs();
    if (!run.next_snapshot) {
        std::printf("Combat Statistics: adventure started (round %d, %s, %s)\n", run.round, ModeOf(run), RoleOf(run));
        run.next_snapshot = now + kSnapshotMs;
        return;
    }
    if (now < run.next_snapshot) return;
    run.next_snapshot = now + kSnapshotMs;
    if (!run.changed) return;
    run.changed = false;
    std::puts("Combat Statistics: snapshot");
    LogTotals(run);
}

// ---- remote combat totals (host -> guest) ----
constexpr int64_t kRemoteMs = 5'000;

struct RemoteInbox {
    std::mutex mutex;
    CombatRemoteSnapshot snapshot{};
    uint16_t from = 0;
    bool fresh = false;
};
RemoteInbox g_remote_inbox;
uint8_t g_last_remote_key[8];
bool g_last_remote_key_known = false;

void ClearRemoteInbox() {
    std::lock_guard<std::mutex> hold(g_remote_inbox.mutex);
    g_remote_inbox.fresh = false;
}

bool HasRemoteTotals(const CombatRemoteCharacter& character) {
    for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric)
        if (character.totals[metric]) return true;
    return false;
}

void ApplyRemoteInbox(Adventure& run) {
    if (!run.open || !run.remote || !run.guest || !run.seats) return;
    CombatRemoteSnapshot snapshot{};
    uint16_t from = 0;
    {
        std::lock_guard<std::mutex> hold(g_remote_inbox.mutex);
        if (!g_remote_inbox.fresh) return;
        g_remote_inbox.fresh = false;
        snapshot = g_remote_inbox.snapshot;
        from = g_remote_inbox.from;
    }
    if (from != run.remote_owner) {
        std::printf("Combat Statistics: remote results ignored (sender 0x%x is not the host)\n", from);
        return;
    }
    if (snapshot.round != uint8_t(run.round)) return;
    if (run.remote_known) {
        if (std::memcmp(run.remote_key, snapshot.adventure, sizeof(run.remote_key))) return;
    } else {
        if (g_last_remote_key_known && !std::memcmp(g_last_remote_key, snapshot.adventure, sizeof(g_last_remote_key)))
            return;
        std::memcpy(run.remote_key, snapshot.adventure, sizeof(run.remote_key));
        run.remote_known = true;
    }
    if (run.remote_last_known && !combat_remote_grows(&run.remote_last, &snapshot)) {
        std::puts("Combat Statistics: remote results ignored (not newer than the last)");
        return;
    }
    run.remote_last = snapshot;
    run.remote_last_known = true;
    std::memcpy(g_last_remote_key, snapshot.adventure, sizeof(g_last_remote_key));
    g_last_remote_key_known = true;
    bool applied = false, matched = false;
    for (int i = 0; i < snapshot.count; ++i) {
        const CombatRemoteCharacter& character = snapshot.characters[i];
        const combat::Fighter owner = combat::SeatFighter(run.seats, character.seat);
        if (owner.status != combat::Fighter::Status::kLocal || owner.klass != character.klass ||
            !appearance_same_identity(owner.identity.data(), character.identity))
            continue;
        matched = true;
        if (!HasRemoteTotals(character)) continue;
        FighterRecord* record = RecordOf(run, owner);
        if (!record) continue;
        uint32_t totals[COMBAT_REMOTE_METRICS] = {};
        const combat::Metric metrics[COMBAT_REMOTE_METRICS] = {combat::Metric::kTotalDamage, combat::Metric::kHighestHit,
                                                               combat::Metric::kEnemiesDefeated,
                                                               combat::Metric::kCriticalHits};
        for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric)
            totals[metric] = uint32_t(std::clamp<int64_t>(combat::At(record->totals, metrics[metric]).value_or(0), 0,
                                                          COMBAT_REMOTE_LIMIT));
        if (!combat_remote_merge(totals, &character)) continue;
        for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric)
            *combat::At(record->totals, metrics[metric]) = totals[metric];
        applied = true;
    }
    if (applied) {
        run.recorded = run.changed = run.unsaved = true;
        std::printf("Combat Statistics: remote results applied (%d character(s))\n", snapshot.count);
    } else if (!matched && !run.remote_seat_warned) {
        run.remote_seat_warned = true;
        std::puts("Combat Statistics: remote results ignored (no local seat matches the host's characters)");
    }
    run.remote_confirmed |= matched;
}

// Each remote seat the room shows has a record from the start, so a guest that deals no damage still gets an
// authoritative zero from the host.
void SeedRemoteCharacters(Adventure& run) {
    if (!run.remote || !run.seats) return;
    for (int slot = 0; slot < party::kSlots; ++slot) {
        const combat::Fighter remote = combat::RemoteSeatFighter(run.seats, slot);
        if (remote.status == combat::Fighter::Status::kRemote) RecordIn(run.remote_characters, remote);
    }
}

void PublishRemote(Adventure& run, bool final) {
    if (!run.remote || run.guest) return;
    const int64_t now = party::NowMs();
    if (!final && now < run.next_remote) return;
    CombatRemoteSnapshot snapshot{};
    if (!combat_remote_key(run.id.c_str(), snapshot.adventure)) return;
    snapshot.round = uint8_t(run.round);
    for (const FighterRecord& character : run.remote_characters) {
        if (character.klass < 0 || snapshot.count >= COMBAT_REMOTE_MAX) continue;
        const combat::Fighter current = combat::RemoteSeatFighter(run.seats, character.seat);
        if (current.status != combat::Fighter::Status::kRemote || current.klass != character.klass ||
            !appearance_same_identity(current.identity.data(), character.identity.data()))
            continue;
        CombatRemoteCharacter& out = snapshot.characters[snapshot.count];
        out.seat = uint8_t(character.seat);
        out.klass = uint8_t(character.klass);
        std::memcpy(out.identity, character.identity.data(), COMBAT_REMOTE_IDENTITY);
        const combat::Metric metrics[COMBAT_REMOTE_METRICS] = {combat::Metric::kTotalDamage, combat::Metric::kHighestHit,
                                                               combat::Metric::kEnemiesDefeated,
                                                               combat::Metric::kCriticalHits};
        for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric) {
            const int64_t value = combat::At(character.totals, metrics[metric]).value_or(0);
            out.totals[metric] = uint32_t(std::clamp<int64_t>(value, 0, COMBAT_REMOTE_LIMIT));
        }
        ++snapshot.count;
    }
    if (!snapshot.count) return;
    uint8_t payload[COMBAT_REMOTE_SIZE];
    const size_t size = combat_remote_encode(&snapshot, payload);
    if (!size) {
        std::puts("Combat Statistics: remote results not sent (a character could not be encoded)");
        return;
    }
    if (!combat_remote_publish(payload, size)) return;
    run.next_remote = now + kRemoteMs;
    if (!run.remote_sent_known || !combat_remote_equal(&run.remote_sent, &snapshot)) {
        run.remote_sent = snapshot;
        run.remote_sent_known = true;
        std::printf("Combat Statistics: remote results sent (%d character(s))\n", snapshot.count);
    }
}

static_assert(combat::kTownRound == BOSS_BATTLE_TOWN_ROUND && combat::kStageEndAct == BOSS_BATTLE_ACT_STAGE_END);

std::atomic<uint64_t> g_party_seats;
std::atomic<bool> g_campaign_saved;

void CampaignSaving() {
    int slot = -1;
    if (!boss_battle_session_active() && boss_battle_campaign_live(&slot)) character_sync::MoveLiveCampaign(slot);
}

// On the thread that settled the cheats: the totals are resolved on the game thread, which alone writes the records.
void CampaignSaved() {
    g_identity_epoch.fetch_add(1);
    g_integrity_marks.fetch_add(1, std::memory_order_relaxed);
    g_campaign_saved.store(true);
}

void FollowCampaign() {
    if (boss_battle_session_active()) return;
    int slot = -1;
    const uint64_t data = boss_battle_campaign_live(&slot);
    if (!data) return;
    const std::span play_data(reinterpret_cast<const uint8_t*>(uintptr_t(data)), size_t(BOSS_BATTLE_PLAY_DATA_BYTES));
    const bool began = character_sync::ObserveLiveCampaign(play_data, slot);
    if (began) {
        runtime_integrity_campaign_changed();
        g_identity_epoch.fetch_add(1);
        g_integrity_marks.fetch_add(1, std::memory_order_relaxed);
    }
    if (const uint32_t seconds = character_sync::LivePlayTime(); seconds) g_campaign_seconds.store(seconds, std::memory_order_relaxed);
    // After another campaign began, once its cheats are settled too (CampaignSaved). A cheat the store does not hold yet
    // would not be seen by what is resolved from the files.
    if (g_campaign_saved.load() && !runtime_integrity_unwritten()) {
        g_campaign_saved.store(false);
        ResolveWaitingCombat(false);
        ResolveWaitingStages(false);
    }
}

static_assert(character_sync::kLivePlayDataSize == BOSS_BATTLE_PLAY_DATA_BYTES);

void FollowAdventure(int act, int round, int end_kind, uint64_t seats) {
    Adventure& run = g_adventure;
    ApplyRemoteInbox(run);
    run.seats = 0;
    g_party_seats.store(seats, std::memory_order_relaxed);
    switch (combat::StepOf(act, round, run.open, seats != 0)) {
    case combat::SceneStep::kNone: return;
    case combat::SceneStep::kFinishTitle:
        FinishCombat(run, "returned to the title");
        run = {};
        return;
    case combat::SceneStep::kFinishTown:
        FinishCombat(run, "returned to town");
        run = {};
        return;
    case combat::SceneStep::kFinishStage: {
        const std::string how = std::string(combat::StageEndText(combat::StageEndOf(end_kind))) + " (end kind " +
                                std::to_string(end_kind) + ")";
        FinishCombat(run, how.c_str());
        run = {};
        return;
    }
    case combat::SceneStep::kOpen: OpenAdventure(run, round); break;
    case combat::SceneStep::kContinue: break;
    }
    run.remote |= combat::RemoteParty(seats);
    run.boss_battle |= boss_battle_session_active() != 0;
    run.seats = seats;
    SeedRemoteCharacters(run);
    PublishRemote(run, false);
    if (!run.recorded) return;
    Snapshot(run);
    Checkpoint(run);
}

void ObserveCombatScene(int act, int round, int end_kind, uint64_t seats) {
    const bool title = act < 0;
    if (!title) FollowCampaign();
    FollowAdventure(act, round, end_kind, seats);
    if (title) character_sync::LeaveLiveCampaign();
}

// Nothing while the campaign is not known: a game identity alone can be another campaign's character.
std::optional<std::string> SeatCharacter(uint64_t seats, int slot) {
    if (character_sync::LiveGeneration().empty()) return std::nullopt;
    const combat::Fighter fighter = combat::SeatFighter(seats, slot);
    if (fighter.status != combat::Fighter::Status::kLocal) return std::nullopt;
    return character_sync::IdentityOf(fighter.identity, fighter.klass);
}

// The integrity roster: the characters of the human seats this PC controls in the party the game is showing.
int PartyRoster(char ids[RUNTIME_INTEGRITY_ROSTER][RUNTIME_INTEGRITY_ID]) {
    const uint64_t seats = g_party_seats.load(std::memory_order_relaxed);
    int count = 0;
    for (int slot = 0; seats && slot < party::kSlots && count < RUNTIME_INTEGRITY_ROSTER; ++slot) {
        const auto id = SeatCharacter(seats, slot);
        if (!id) continue;
        std::snprintf(ids[count++], RUNTIME_INTEGRITY_ID, "%s", id->c_str());
    }
    return count;
}

// The character a cheat benefited: 1 for a human seat this PC controls, 0 for any other unit, -1 when unknown.
int UnitCharacter(uint64_t unit_or_owner, char id[RUNTIME_INTEGRITY_ID]) {
    const combat::Fighter fighter = combat::BeneficiaryFighter(g_party_seats.load(std::memory_order_relaxed), unit_or_owner);
    if (fighter.status == combat::Fighter::Status::kIgnored) return 0;
    const auto character = fighter.status == combat::Fighter::Status::kLocal
                                ? character_sync::IdentityOf(fighter.identity, fighter.klass)
                                : std::nullopt;
    if (!character || character_sync::LiveGeneration().empty()) return -1;
    std::snprintf(id, RUNTIME_INTEGRITY_ID, "%s", character->c_str());
    return 1;
}

// A record the game checks while it loads is one the save holds, so it is named before the campaign is known.
int RecordCharacter(uint64_t record, char id[RUNTIME_INTEGRITY_ID]) {
    if (!record) return -1;
    const auto* bytes = reinterpret_cast<const uint8_t*>(uintptr_t(record));
    const auto character = character_sync::IdentityOf(
        std::span<const uint8_t, APPEARANCE_IDENTITY_BYTES>(bytes + APPEARANCE_RECORD_IDENTITY, APPEARANCE_IDENTITY_BYTES),
        bytes[APPEARANCE_RECORD_CLASS]);
    if (!character) return -1;
    std::snprintf(id, RUNTIME_INTEGRITY_ID, "%s", character->c_str());
    return 1;
}

// Player 1's character on this PC, the one a stage or Boss Battle result belongs to.
int LocalCharacterIntegrity() {
    const uint64_t seats = g_party_seats.load(std::memory_order_relaxed);
    const int slot = runtime_online_active() ? online::room_view().slot : 0;
    const auto id = seats && party::ValidSlot(slot) ? SeatCharacter(seats, slot) : std::nullopt;
    return id ? ResultIntegrity(Integrity(*id), -1) : ResultIntegrity(std::nullopt, Integrity(""));
}

// A stage whose character's integrity cannot be told, as the save does not name it yet or the files cannot be read now, waits
// for the next save. A cheat during the stage already decides it.
bool HoldStage(const BossBattleTelemetryStage& stage) {
    if (stage.save_integrity >= 0 || stage.attempt_flags) return false;
    const uint64_t seats = g_party_seats.load(std::memory_order_relaxed);
    const int slot = runtime_online_active() ? online::room_view().slot : 0;
    const auto native = seats && party::ValidSlot(slot) ? SeatCharacter(seats, slot) : std::nullopt;
    auto campaign = character_sync::LiveCampaign();
    char title[16], dir[33];
    if (!native || !campaign || !runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir))) {
        std::printf("Boss Battle Telemetry: stage %.8s has no known character; it is sent without one and does not rank\n", stage.id);
        return false;
    }
    if (const uint32_t seconds = g_campaign_seconds.load(std::memory_order_relaxed)) campaign->play_time = seconds;
    return g_stage_keeper->Keep({g_stage_account, title, dir, *native, std::move(*campaign), stage, 0});
}

void RecoverInterruptedAdventure() {
    ResolveWaitingCombat(true);
    combat::Recovered recovered;
    switch (combat::RecoverOpenAdventure(g_combat_dir, &recovered)) {
    case combat::Saved::kNothing: return;
    case combat::Saved::kSaved:
        std::printf("Combat Statistics: the last game closed during an adventure; %zu character record(s) saved locally, "
                    "%zu eligible when last checkpointed\n", recovered.records.size(), recovered.eligible.size());
        Publish(recovered.adventure, recovered.eligible);
        return;
    case combat::Saved::kAlreadySaved:
        std::puts("Combat Statistics: the last game's adventure checkpoint was already in the local records");
        return;
    case combat::Saved::kFailed:
        std::puts("Combat Statistics: the last game's adventure checkpoint could not be saved; it is kept for the next start");
        return;
    }
}

bool CombatPublishing(const std::filesystem::path& path) {
    const LauncherSettings settings(path);
    return LeaderboardsPublishing(settings);
}

Delivery SendCombat(const std::filesystem::path& path, const std::string& url, const net::Json& hello,
                    const std::string& account, const std::vector<net::Json>& events) {
    Delivery out;
    net::OnlineConfig config = ReadOnlineConfig(path);
    net::apply_environment(config);
    auto discard = [&](const char* why) {
        out.kind = Delivery::Kind::kAnswered;
        for (const auto& event : events) {
            out.results.push_back({event["id"].as_string(), "rejected", "no_consent"});
            std::printf("Combat Statistics: batch %.8s dropped: %s\n", event["id"].as_string().c_str(), why);
        }
        return out;
    };
    if (!config.enabled || !CombatPublishing(path)) return discard("publishing was turned off");
    net::LobbySession session;
    net::Json reply;
    if (!session.open(url, hello, &reply, &out.error)) return out;
    if (reply["capabilities"]["leaderboards"].as_int() < 6) {
        out.kind = Delivery::Kind::kUnsupported;
        out.error = "the lobby does not support Combat Statistics yet";
        return out;
    }
    // The lobby judges a batch by the characters it last received and refuses it for good: they go first.
    bool complete = false;
    if (const auto update = PendingCharacters(g_combat_dir, account, &complete)) {
        const std::string refused = SendCharacters(session, g_combat_dir, account, *update);
        if (refused != "ok" && refused != "bad_request" && refused != "not_participating") {
            out.kind = refused == "limit" ? Delivery::Kind::kLimited : Delivery::Kind::kFailed;
            out.error = "the characters are not synced yet (" + refused + ")";
            return out;
        }
    }
    auto list = net::Json::Array();
    for (const auto& event : events) list.push(event);
    auto body = net::Json::Object();
    body.set("events", std::move(list));
    std::string code;
    std::printf("Combat Statistics: sending %zu batch(es)\n", events.size());
    const auto answer = session.call("leaderboards.combat", std::move(body), &code);
    if (!answer) {
        if (code == "not_participating") return discard("Leaderboard Participation is off");
        out.kind = code == "limit" ? Delivery::Kind::kLimited : Delivery::Kind::kFailed;
        out.error = "combat report answered " + code;
        return out;
    }
    for (const auto& result : (*answer)["results"].items()) {
        const auto& status = result["status"].as_string();
        const auto& reason = result["reason"].as_string();
        std::printf("Combat Statistics: batch %.8s %s%s%s%s\n", result["id"].as_string().c_str(), status.c_str(),
                    reason.empty() ? "" : " (", reason.c_str(), reason.empty() ? "" : ")");
        if (status == "accepted" || status == "duplicate" || status == "rejected")
            out.results.push_back({result["id"].as_string(), status, reason});
    }
    if (!out.results.empty()) out.kind = Delivery::Kind::kAnswered;
    else out.error = "combat character records are waiting for save synchronization";
    return out;
}

const char* PublishingOff(bool online_play, const std::filesystem::path& settings) {
    if (!online_play) return "Online Play is off";
    const LauncherSettings launcher(settings);
    if (!LeaderboardsConfirmed(launcher)) return "the Leaderboards notice was not confirmed";
    if (!launcher.GetBool(kLeaderboardParticipationKey, true)) return "Leaderboard Participation is off";
    return nullptr;
}

} // namespace

extern "C" void combat_remote_internal_update(uint16_t from, const uint8_t* data, size_t size) {
    CombatRemoteSnapshot snapshot;
    if (!combat_remote_decode(data, size, &snapshot) || snapshot.count <= 0) return;
    std::lock_guard<std::mutex> hold(g_remote_inbox.mutex);
    g_remote_inbox.snapshot = snapshot;
    g_remote_inbox.from = from;
    g_remote_inbox.fresh = true;
}

extern "C" void combat_statistics_cheat_used() {
    g_combat_cheat_epoch.fetch_add(1, std::memory_order_relaxed);
    RevokeCheckpoint();
}

extern "C" void combat_statistics_integrity_changed() {
    g_integrity_marks.fetch_add(1, std::memory_order_relaxed);
}

extern "C" void combat_statistics_service_start(const char* settings_file, const char* user_dir, int online_play) {
    g_combat_dir = PathFromUtf8(user_dir && *user_dir ? user_dir : "user");
    g_online_combat = online_play != 0;
    runtime_integrity_set_roster(PartyRoster);
    runtime_integrity_set_unit_character(UnitCharacter);
    runtime_integrity_set_record_character(RecordCharacter);
    runtime_integrity_set_save_observers(CampaignSaving, CampaignSaved);
    boss_battle_set_scene_observer(ObserveCombatScene);
    combat_hook_observe(ObserveCombatHealth);
    const auto settings = PathFromUtf8(settings_file ? settings_file : "");
    const auto file = g_combat_dir / kCombatQueueFile;
    if (const char* off = PublishingOff(online_play != 0, settings)) {
        std::error_code error;
        std::filesystem::remove(file, error);
        std::printf("Combat Statistics: local records on; publishing off (%s)\n", off);
        RecoverInterruptedAdventure();
        return;
    }
    net::OnlineConfig config = ReadOnlineConfig(settings);
    net::apply_environment(config);
    const net::Identity identity = net::load_identity(g_combat_dir);
    if (!identity.ok() || config.lobby.empty()) {
        std::puts("Combat Statistics: local records on; publishing off (no online identity or lobby)");
        RecoverInterruptedAdventure();
        return;
    }
    const auto hello = net::hello_body(identity, net::online_name(config.name), net::kOnlineGame, false);
    const boss_telemetry::Consent consent{false, true};
    boss_telemetry::Queue queue(file, identity.account);
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const size_t waiting = queue.Load(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(now).count()), consent);
    auto sender = new boss_telemetry::Sender(
        std::move(queue), [settings, url = config.lobby, hello, account = std::to_string(identity.account)](
                              const std::vector<net::Json>& events) {
            return SendCombat(settings, url, hello, account, events);
        }, net::port_version(), nullptr, consent);
    g_combat_sender = sender;
    sender->StartThread();
    std::printf("Combat Statistics: local records on; publishing on, %zu batch(es) waiting\n", waiting);
    RecoverInterruptedAdventure();
}

// The lobby's integrity_flags: the characters this PC plays in the party the game is showing; before one is chosen, the
// save's, which the lobby is sent again once the party is known.
extern "C" int combat_statistics_party_integrity() {
    char ids[RUNTIME_INTEGRITY_ROSTER][RUNTIME_INTEGRITY_ID];
    const int count = PartyRoster(ids);
    if (count <= 0) return Integrity("");
    int flags = 0;
    for (int i = 0; i < count; ++i) {
        const int character = Integrity(ids[i]);
        if (character < 0) return -1;
        flags |= character;
    }
    return flags;
}

// The stages still in memory cannot wait for another save: they are queued as they are.
extern "C" void combat_statistics_service_exit() {
    runtime_integrity_finish();
    const std::shared_ptr<boss_telemetry::Sender> sender = g_stage_sender.lock();
    if (!sender || !g_stage_keeper) return;
    const std::vector<BossBattleTelemetryStage> refused = g_stage_keeper->Retry(true);
    for (const BossBattleTelemetryStage& stage : refused) sender->PublishStage(stage);
    if (!refused.empty()) sender->Settle();
}

extern "C" void boss_battle_telemetry_service_start(const char* settings_file, const char* user_dir, int share, int publish) {
    const std::filesystem::path dir = PathFromUtf8(user_dir && *user_dir ? user_dir : "user");
    const std::filesystem::path file = dir / boss_telemetry::kQueueFile;
    const BossBattleTelemetryProbes probes = {CheatsActive, LocalCharacterIntegrity, SeatHuman, LocalPlayer};
    boss_battle_telemetry_set_probes(&probes);
    boss_battle_telemetry_set_online_source(boss_battle_online_telemetry_view);
    std::error_code error;
    trophy_runtime_set_unlock_listener(nullptr);
    if (!share && !publish) {
        if (std::filesystem::remove(file, error))
            std::printf("Boss Battle Telemetry: sharing is off; results waiting for delivery were discarded\n");
        combat::DiscardWaitingStages(dir);
        boss_telemetry::Install(nullptr);
        return;
    }
    net::OnlineConfig config = ReadOnlineConfig(PathFromUtf8(settings_file ? settings_file : ""));
    net::apply_environment(config);
    const net::Identity identity = net::load_identity(dir);
    if (!identity.ok() || config.lobby.empty()) {
        std::printf("Boss Battle Telemetry: sharing is on but unavailable (%s)\n",
                    identity.ok() ? "no lobby address" : identity.error.c_str());
        boss_telemetry::Install(nullptr);
        return;
    }
    const boss_telemetry::Consent consent{share != 0, publish != 0};
    boss_telemetry::Queue queue(file, identity.account);
    const size_t dropped = queue.Load(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   std::chrono::system_clock::now().time_since_epoch()).count()),
                                      consent);
    if (dropped) std::printf("Boss Battle Telemetry: %zu stored result(s) dropped (expired, unreadable or another account)\n", dropped);
    queue.Save();
    const net::Json hello = net::hello_body(identity, net::online_name(config.name), net::kOnlineGame, false);
    const std::string url = config.lobby;
    auto sender = std::make_shared<boss_telemetry::Sender>(
        std::move(queue), [url, hello](const std::vector<net::Json>& events) { return Send(url, hello, events); },
        net::port_version(), nullptr, consent);
    std::printf("Boss Battle Telemetry: statistics %s, leaderboards %s, %zu result(s) waiting for delivery\n",
                share ? "on" : "off", publish ? "on" : "off", sender->pending());
    sender->StartThread();
    if (!publish) combat::DiscardWaitingStages(dir);
    if (publish) {
        g_stage_dir = dir;
        g_stage_account = std::to_string(identity.account);
        g_stage_keeper = std::make_unique<combat::StageKeeper>(dir);
        g_stage_sender = sender;
        sender->SetStageHold(HoldStage);
        ResolveWaitingStages(true);
        char np[16];
        int32_t trophies = 0;
        if (trophy_runtime_set_info(np, sizeof(np), &trophies)) {
            sender->Publish(boss_telemetry::TrophySetJson(boss_telemetry::NewEventId(), np, trophies,
                                                         runtime_integrity_session_flags(), sender->version()));
            g_trophy_sender = sender;
            trophy_runtime_set_unlock_listener(OnTrophyEarned);
        }
        std::thread(SyncCharactersForever, dir, url, hello, std::to_string(identity.account)).detach();
    }
    // Never released: joining at process exit could wait for a delivery in flight.
    new std::shared_ptr<boss_telemetry::Sender>(sender);
    boss_telemetry::Install(std::move(sender));
}
