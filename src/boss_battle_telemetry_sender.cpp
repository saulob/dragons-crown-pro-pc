#include "boss_battle_telemetry_sender.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "difficulty.h"
#include "net/crypto.h"

namespace dcp::boss_telemetry {
namespace {

constexpr char kHeader[] = "DCPBT 1";
const char* const kClasses[] = {"fighter", "amazon", "elf", "dwarf", "sorceress", "wizard"};
const char* const kModes[] = {"unknown", "solo", "solo_npc", "local_coop", "online_coop"};
const char* const kRoles[] = {"none", "host", "guest"};
const char* const kOutcomes[] = {"win", "death", "quit", "interrupted", "unknown"};
const char* const kRunOutcomes[] = {"clear", "death", "quit", "interrupted", "unknown"};

Json OrNull(int value, int unknown_below = 0) {
    return value < unknown_below ? Json() : Json(value);
}

Json ClassOf(int index) {
    return index >= 0 && index < 6 ? Json(kClasses[index]) : Json();
}

Json DifficultyOf(int raw) {
    if (raw < 0) return Json();
    const DcpDifficulty difficulty = dcp_difficulty_of(raw);
    return difficulty == DCP_DIFFICULTY_UNKNOWN ? Json() : Json(dcp_difficulty_wire(difficulty));
}

Json Reasons(unsigned bits) {
    Json list = Json::Array();
    for (unsigned bit = 1; bit; bit <<= 1)
        if (bits & bit)
            if (const char* name = boss_battle_telemetry_reason_name(bit)) list.push(name);
    return list;
}

void Context(Json& e, int class_index, int level, int difficulty, BossBattleTelemetryMode mode, int humans,
             BossBattleTelemetryRole role, int save_integrity, unsigned attempt_flags, unsigned ineligible,
             const std::string& version) {
    e.set("format", int(BOSS_BATTLE_TELEMETRY_FORMAT));
    e.set("class", ClassOf(class_index));
    e.set("level", level >= 1 && level <= 99 ? Json(level) : Json());
    e.set("difficulty", DifficultyOf(difficulty));
    e.set("mode", kModes[mode]);
    e.set("humans", humans >= 1 && humans <= 4 ? Json(humans) : Json());
    e.set("role", kRoles[role]);
    e.set("integrity", save_integrity >= 0 && save_integrity <= 3 ? Json(save_integrity) : Json());
    e.set("attempt_flags", int(attempt_flags & 0xff));
    e.set("eligible", ineligible == 0);
    e.set("ineligible", Reasons(ineligible));
    e.set("version", version);
}

uint64_t SystemMs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count());
}

bool WriteAtomically(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::path temporary = path;
    temporary += ".tmp";
#ifdef _WIN32
    FILE* out = _wfopen(temporary.c_str(), L"wb");
#else
    FILE* out = std::fopen(temporary.c_str(), "wb");
#endif
    if (!out) return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), out) == text.size() && std::fflush(out) == 0;
#ifdef _WIN32
    ok = ok && FlushFileBuffers(HANDLE(_get_osfhandle(_fileno(out))));
#else
    ok = ok && fsync(fileno(out)) == 0;
#endif
    ok = std::fclose(out) == 0 && ok;
#ifdef _WIN32
    ok = ok && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    ok = ok && std::rename(temporary.c_str(), path.c_str()) == 0;
#endif
    if (!ok) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    }
    return ok;
}

std::string Short(const std::string& id) {
    return id.substr(0, 8);
}

std::atomic<int> frames_per_tick{1};

} // namespace

static bool LeaderboardsOnly(const Json& event) {
    const std::string& kind = event["kind"].as_string();
    return kind == "stage" || kind == "trophy" || kind == "trophy_set" || kind == "combat";
}

void Stamp(Json& event, const Consent& consent, int frames) {
    event.set("share", consent.share);
    event.set("publish", consent.publish);
    event.set("frames_per_tick", frames >= 1 && frames <= 8 ? frames : 1);
}

bool Wanted(const Json& event, const Consent& consent) {
    if (LeaderboardsOnly(event)) return consent.publish;
    if (consent.share) return true;
    if (!consent.publish || !event["eligible"].as_bool()) return false;
    return event["kind"].as_string() == "run" || event["outcome"].as_string() == "win";
}

bool Narrow(Json& event, const Consent& consent) {
    const bool share = consent.share && event["share"].as_bool(true);
    const bool publish = consent.publish && event["publish"].as_bool();
    event.set("share", share);
    event.set("publish", publish);
    return (share || publish) && Wanted(event, Consent{share, publish});
}

Json AttemptJson(const BossBattleTelemetryAttempt& a, const std::string& version) {
    Json e = Json::Object();
    e.set("id", a.id);
    e.set("kind", "attempt");
    e.set("attempt", a.attempt);
    e.set("run", a.run[0] ? Json(a.run) : Json());
    e.set("run_position", a.run[0] ? OrNull(a.run_position) : Json());
    e.set("boss", a.boss ? a.boss : "");
    e.set("npcs", a.npcs >= 0 && a.npcs <= 3 ? Json(a.npcs) : Json());
    e.set("encounter", a.encounter[0] ? Json(a.encounter) : Json());
    e.set("outcome", kOutcomes[a.outcome]);
    e.set("timing", a.timing_known ? Json(int(BOSS_BATTLE_TELEMETRY_TIMING)) : Json());
    e.set("fight_ticks", a.timing_known ? Json(a.fight_ticks) : Json());
    e.set("fight_ms", a.timing_known ? Json(a.fight_ms) : Json());
    e.set("wall_ms", a.timing_known ? Json(a.wall_ms) : Json());
    Context(e, a.class_index, a.level, a.difficulty, a.mode, a.humans, a.role, a.save_integrity, a.attempt_flags, a.ineligible,
            version);
    return e;
}

Json StageJson(const BossBattleTelemetryStage& s, const std::string& version) {
    Json e = Json::Object();
    e.set("id", s.id);
    e.set("kind", "stage");
    e.set("round", s.round);
    e.set("outcome", s.outcome == BOSS_BATTLE_STAGE_CLEAR ? "clear" : s.outcome == BOSS_BATTLE_STAGE_FAIL ? "fail" : "left");
    Context(e, s.class_index, s.level, -1, s.mode, -1, BOSS_BATTLE_TELEMETRY_ROLE_NONE, s.save_integrity, s.attempt_flags,
            s.ineligible, version);
    return e;
}

Json TrophyJson(const std::string& id, const std::string& np, int trophy, int grade, int save_integrity, unsigned attempt_flags,
                const std::string& version) {
    static const char* const kGrades[] = {"unknown", "platinum", "gold", "silver", "bronze"};
    Json e = Json::Object();
    e.set("id", id);
    e.set("kind", "trophy");
    e.set("np", np);
    e.set("trophy", trophy);
    e.set("grade", kGrades[grade >= 0 && grade <= 4 ? grade : 0]);
    Context(e, -1, 0, -1, BOSS_BATTLE_TELEMETRY_MODE_UNKNOWN, -1, BOSS_BATTLE_TELEMETRY_ROLE_NONE, save_integrity, attempt_flags,
            boss_battle_telemetry_ineligible(save_integrity, attempt_flags, 0, 1), version);
    return e;
}

Json TrophySetJson(const std::string& id, const std::string& np, int trophies, int save_integrity, const std::string& version) {
    Json e = TrophyJson(id, np, 0, 0, save_integrity, 0, version);
    e.set("kind", "trophy_set");
    e.set("trophies", trophies >= 1 && trophies <= 128 ? trophies : 49);
    return e;
}

Json RunJson(const BossBattleTelemetryRun& r, const std::string& version) {
    Json e = Json::Object();
    e.set("id", r.id);
    e.set("kind", "run");
    e.set("run", r.run);
    e.set("outcome", kRunOutcomes[r.outcome]);
    e.set("cleared", r.cleared >= 0 ? Json(r.cleared) : Json());
    e.set("combat_ms", Json(r.combat_ms));
    e.set("timing", int(BOSS_BATTLE_TELEMETRY_TIMING));
    Context(e, r.class_index, r.level, r.difficulty, r.mode, r.humans, r.role, r.save_integrity, r.attempt_flags, r.ineligible,
            version);
    return e;
}

Queue::Queue(std::filesystem::path file, uint64_t account) : file_(std::move(file)), account_(account) {}

size_t Queue::Load(uint64_t now_ms, const Consent& consent) {
    entries_.clear();
    std::error_code error;
    if (!std::filesystem::exists(file_, error)) return 0;
    std::ifstream in(file_, std::ios::binary);
    std::string line;
    size_t dropped = 0;
    const std::string header = std::string(kHeader) + " " + std::to_string(account_);
    if (!std::getline(in, line) || line != header) {
        size_t lines = 0;
        while (std::getline(in, line)) ++lines;
        in.close();
        std::filesystem::remove(file_, error);
        return lines;
    }
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        char state = 0;
        Entry entry;
        std::string json;
        fields >> state >> entry.recorded_ms;
        std::getline(fields >> std::ws, json);
        std::optional<Json> event = Json::parse(json);
        if ((state != 'o' && state != 'f') || !event || !event->is_object() || (*event)["id"].as_string().size() != 32 ||
            now_ms - std::min(now_ms, entry.recorded_ms) > kMaxAgeMs) {
            ++dropped;
            continue;
        }
        entry.event = std::move(*event);
        if (state == 'o') entry.event.set("outcome", "interrupted");
        if (!Narrow(entry.event, consent)) {
            ++dropped;
            continue;
        }
        entries_.push_back(std::move(entry));
    }
    Trim();
    return dropped;
}

bool Queue::Save() const {
    std::string text = std::string(kHeader) + " " + std::to_string(account_) + "\n";
    for (const Entry& entry : entries_)
        text += std::string(entry.open ? "o " : "f ") + std::to_string(entry.recorded_ms) + " " + entry.event.dump() + "\n";
    std::error_code error;
    std::filesystem::create_directories(file_.parent_path(), error);
    return WriteAtomically(file_, text);
}

void Queue::Open(Json event, uint64_t now_ms) {
    entries_.push_back({true, now_ms, std::move(event)});
    Trim();
}

void Queue::Finish(Json event, uint64_t now_ms) {
    const std::string& id = event["id"].as_string();
    for (Entry& entry : entries_) {
        if (entry.event["id"].as_string() == id) {
            entry.open = false;
            entry.event = std::move(event);
            return;
        }
    }
    entries_.push_back({false, now_ms, std::move(event)});
    Trim();
}

void Queue::Trim() {
    while (entries_.size() > kQueueMax) {
        auto oldest = std::find_if(entries_.begin(), entries_.end(), [](const Entry& e) { return !e.open; });
        if (oldest == entries_.end()) oldest = entries_.begin();
        std::printf("Boss Battle Telemetry: delivery failed id=%s (queue full, oldest result dropped)\n",
                    Short(oldest->event["id"].as_string()).c_str());
        entries_.erase(oldest);
    }
}

std::vector<Json> Queue::Batch(uint64_t now_ms) {
    std::vector<Json> batch;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (!it->open && now_ms - std::min(now_ms, it->recorded_ms) > kMaxAgeMs) {
            std::printf("Boss Battle Telemetry: delivery failed id=%s (expired before delivery)\n",
                        Short(it->event["id"].as_string()).c_str());
            it = entries_.erase(it);
            continue;
        }
        if (!it->open && batch.size() < kBatchMax) {
            Json event = it->event;
            event.set("age_ms", Json(int64_t(now_ms - std::min(now_ms, it->recorded_ms))));
            batch.push_back(std::move(event));
        }
        ++it;
    }
    return batch;
}

void Queue::Remove(const std::string& id) {
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&](const Entry& e) { return !e.open && e.event["id"].as_string() == id; }),
                   entries_.end());
}

size_t Queue::Pending() const {
    return size_t(std::count_if(entries_.begin(), entries_.end(), [](const Entry& e) { return !e.open; }));
}

Sender::Sender(Queue queue, Transport transport, std::string version, std::function<uint64_t()> now_ms, Consent consent)
    : queue_(std::move(queue)), transport_(std::move(transport)), version_(std::move(version)), now_ms_(std::move(now_ms)),
      consent_(consent) {
    if (!now_ms_) now_ms_ = SystemMs;
}

void Sender::Take(bool open, Json event) {
    Stamp(event, consent_, frames_per_tick.load());
    if (open ? !consent_.share : !Wanted(event, consent_)) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        inbox_.push_back({open, std::move(event)});
    }
    wake_.notify_all();
}

Sender::~Sender() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Sender::Started(const BossBattleTelemetryAttempt& attempt) {
    Json event = AttemptJson(attempt, version_);
    event.set("outcome", "interrupted");
    Take(true, std::move(event));
}

void Sender::Finished(const BossBattleTelemetryAttempt& attempt) {
    Take(false, AttemptJson(attempt, version_));
}

void Sender::RunFinished(const BossBattleTelemetryRun& run) {
    Take(false, RunJson(run, version_));
}

void Sender::Publish(Json event) {
    Take(false, std::move(event));
}

void Sender::StageFinished(const BossBattleTelemetryStage& stage) {
    if (!stage_hold_ || !stage_hold_(stage)) Publish(StageJson(stage, version_));
}

void Sender::PublishStage(BossBattleTelemetryStage stage) {
    stage.ineligible = boss_battle_telemetry_ineligible(stage.save_integrity, stage.attempt_flags, 0, 1);
    Publish(StageJson(stage, version_));
}

size_t Sender::pending() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.Pending();
}

bool Sender::Store(uint64_t now) {
    std::vector<Inbox> taken;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        taken.swap(inbox_);
    }
    if (taken.empty()) return true;
    std::lock_guard<std::mutex> lock(mutex_);
    for (Inbox& item : taken) {
        if (item.open) queue_.Open(std::move(item.event), now);
        else queue_.Finish(std::move(item.event), now);
    }
    return queue_.Save();
}

bool Sender::Settle() {
    return Store(now_ms_());
}

void Sender::Step() {
    const uint64_t now = now_ms_();
    if (!Store(now)) std::printf("Boss Battle Telemetry: the waiting results could not be saved\n");
    Deliver(now);
}

void Sender::Deliver(uint64_t now) {
    for (int round = 0; round < 10 && now >= next_try_ms_; ++round) {
        std::vector<Json> batch;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            batch = queue_.Batch(now);
        }
        if (batch.empty()) return;
        const Delivery delivery = transport_(batch);
        std::lock_guard<std::mutex> lock(mutex_);
        if (delivery.kind == Delivery::Kind::kAnswered) {
            retry_ms_ = 0;
            for (const Delivery::Result& result : delivery.results) {
                queue_.Remove(result.id);
                if (result.status == "rejected")
                    std::printf("Boss Battle Telemetry: delivery failed id=%s (refused: %s)\n", Short(result.id).c_str(),
                                result.reason.c_str());
                else
                    std::printf("Boss Battle Telemetry: result accepted id=%s%s\n", Short(result.id).c_str(),
                                result.status == "duplicate" ? " (already received)" : "");
            }
            queue_.Save();
            if (delivery.results.empty()) return;
            continue;
        }
        retry_ms_ = delivery.kind == Delivery::Kind::kUnsupported ? kRetryMaxMs
                    : retry_ms_ ? std::min(retry_ms_ * 2, kRetryMaxMs)
                                : kRetryFirstMs;
        next_try_ms_ = now + retry_ms_;
        std::printf("Boss Battle Telemetry: delivery deferred, %zu result(s) kept, next try in %llu s (%s)\n", queue_.Pending(),
                    (unsigned long long)(retry_ms_ / 1000),
                    delivery.kind == Delivery::Kind::kUnsupported && delivery.error.empty() ? "the lobby does not take Boss Battle results yet"
                    : delivery.kind == Delivery::Kind::kLimited   ? "the lobby asked to slow down"
                                                                  : delivery.error.c_str());
        return;
    }
}

void Sender::Run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        lock.unlock();
        Step();
        lock.lock();
        if (stopping_) break;
        if (!inbox_.empty()) continue;
        if (queue_.Pending()) {
            const uint64_t now = now_ms_();
            const uint64_t wait = next_try_ms_ > now ? next_try_ms_ - now : 1000;
            wake_.wait_for(lock, std::chrono::milliseconds(wait), [&] { return stopping_ || !inbox_.empty(); });
        } else {
            wake_.wait(lock, [&] { return stopping_ || !inbox_.empty(); });
        }
    }
}

void Sender::StartThread() {
    thread_ = std::thread([this] { Run(); });
}

namespace {

std::shared_ptr<Sender>& Current() {
    static std::shared_ptr<Sender> sender;
    return sender;
}

void NewId(char out[BOSS_BATTLE_TELEMETRY_ID]) {
    uint8_t bytes[16];
    if (!net::random_bytes(bytes, sizeof(bytes))) {
        const uint64_t a = net::random_u64() ^ SystemMs(), b = net::random_u64();
        std::memcpy(bytes, &a, 8);
        std::memcpy(bytes + 8, &b, 8);
    }
    const std::string hex = net::hex_encode(bytes, sizeof(bytes));
    std::snprintf(out, BOSS_BATTLE_TELEMETRY_ID, "%s", hex.c_str());
}

void OnStarted(const BossBattleTelemetryAttempt* attempt) {
    if (const auto& sender = Current()) sender->Started(*attempt);
}

void OnFinished(const BossBattleTelemetryAttempt* attempt) {
    if (const auto& sender = Current()) sender->Finished(*attempt);
}

void OnRunFinished(const BossBattleTelemetryRun* run) {
    if (const auto& sender = Current()) sender->RunFinished(*run);
}

void OnStageFinished(const BossBattleTelemetryStage* stage) {
    if (const auto& sender = Current()) sender->StageFinished(*stage);
}

} // namespace

std::string NewEventId() {
    char id[BOSS_BATTLE_TELEMETRY_ID];
    NewId(id);
    return id;
}

void Install(std::shared_ptr<Sender> sender) {
    Current() = std::move(sender);
    if (!Current()) {
        boss_battle_telemetry_set_sink(nullptr);
        return;
    }
    const BossBattleTelemetrySink sink = {OnStarted, OnFinished, OnRunFinished, NewId, OnStageFinished};
    boss_battle_telemetry_set_sink(&sink);
}

} // namespace dcp::boss_telemetry

extern "C" void boss_battle_telemetry_set_frames_per_tick(int frames) {
    dcp::boss_telemetry::frames_per_tick.store(frames >= 1 && frames <= 8 ? frames : 1);
}
