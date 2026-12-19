// Share Boss Battle Statistics without a game or a network: attempt events, modes, per-attempt integrity, Fight All runs,
// the delivery queue on disk and the retry policy against a scripted lobby.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "boss_battle_telemetry.h"
#include "boss_battle_telemetry_sender.h"

namespace fs = std::filesystem;
using dcp::net::Json;
namespace bt = dcp::boss_telemetry;

namespace {

int failures = 0;
#define CHECK(cond)                                             \
    do {                                                        \
        if (!(cond)) {                                          \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond); \
            ++failures;                                         \
        }                                                       \
    } while (0)

// Only a folder this run created under the system temp folder, with this suite's prefix, is ever deleted.
class TempDir {
public:
    TempDir() {
        const fs::path base = fs::weakly_canonical(fs::temp_directory_path());
        path_ = base / ("dcp-boss-telemetry-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path_);
    }
    ~TempDir() {
        const fs::path base = fs::weakly_canonical(fs::temp_directory_path());
        const fs::path real = fs::weakly_canonical(path_);
        const std::string name = real.filename().string();
        if (real.parent_path() == base && name.rfind("dcp-boss-telemetry-tests-", 0) == 0) fs::remove_all(real);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

struct Captured {
    std::vector<BossBattleTelemetryAttempt> started, finished;
    std::vector<BossBattleTelemetryRun> runs;
    unsigned next_id = 0;
} captured;

void Started(const BossBattleTelemetryAttempt* a) { captured.started.push_back(*a); }
void Finished(const BossBattleTelemetryAttempt* a) { captured.finished.push_back(*a); }
void RunFinished(const BossBattleTelemetryRun* r) { captured.runs.push_back(*r); }
void NewId(char out[BOSS_BATTLE_TELEMETRY_ID]) { std::snprintf(out, BOSS_BATTLE_TELEMETRY_ID, "%032x", ++captured.next_id); }

struct Game {
    int cheats = 0;
    int save = 0;
    int seat = 0; // what a seat past Player 1 is: 1 player, 0 NPC, -1 unknown
    BossBattleTelemetryOnline online{};
} game;

int CheatsActive() { return game.cheats; }
int CharacterIntegrity() { return game.save; }
int SeatHuman(int slot) { return slot == 0 ? 1 : game.seat; }
int OnlineView(BossBattleTelemetryOnline* out) {
    *out = game.online;
    return 1;
}

void Reset() {
    captured = Captured{};
    game = Game{};
    boss_battle_telemetry_reset();
    const BossBattleTelemetrySink sink = {Started, Finished, RunFinished, NewId, nullptr};
    boss_battle_telemetry_set_sink(&sink);
    const BossBattleTelemetryProbes probes = {CheatsActive, CharacterIntegrity, SeatHuman, nullptr};
    boss_battle_telemetry_set_probes(&probes);
    boss_battle_telemetry_set_online_source(OnlineView);
}

BossBattleTelemetryStart Start(int seats = 1, const char* boss = "harpy") {
    BossBattleTelemetryStart s{};
    s.boss = boss;
    s.class_index = 3;
    s.level = 25;
    s.difficulty = 1;
    s.party_slots = seats;
    for (int i = 0; i < seats; ++i) s.local_slots[i] = i;
    s.local_count = seats;
    s.host_ms = 1000;
    return s;
}

// One fight from Playable: `ticks` simulation ticks, then the outcome.
void Fight(const BossBattleTelemetryStart& start, BossBattleTelemetryOutcome outcome, uint32_t ticks = 600) {
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    for (uint32_t i = 0; i < ticks; ++i) boss_battle_telemetry_tick();
    boss_battle_telemetry_attempt_end(outcome, ticks, ticks * 1000 / 60, start.host_ms + ticks * 1000 / 60 + 40);
}

void TestEligibility() {
    CHECK(boss_battle_telemetry_ineligible(0, 0, 1, 1) == 0);
    CHECK(boss_battle_telemetry_ineligible(1, 0, 1, 1) == BOSS_BATTLE_INELIGIBLE_SAVE_CHEATS);
    CHECK(boss_battle_telemetry_ineligible(2, 0, 1, 1) == BOSS_BATTLE_INELIGIBLE_SAVE_EDITOR);
    CHECK(boss_battle_telemetry_ineligible(3, 0, 1, 1) == (BOSS_BATTLE_INELIGIBLE_SAVE_CHEATS | BOSS_BATTLE_INELIGIBLE_SAVE_EDITOR));
    CHECK(boss_battle_telemetry_ineligible(-1, 0, 1, 1) == BOSS_BATTLE_INELIGIBLE_INTEGRITY_UNKNOWN);
    CHECK(boss_battle_telemetry_ineligible(7, 0, 1, 1) == BOSS_BATTLE_INELIGIBLE_INTEGRITY_UNKNOWN);
    CHECK(boss_battle_telemetry_ineligible(0, BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE, 0, 1) == BOSS_BATTLE_INELIGIBLE_CHEAT_ACTIVE);
    CHECK(boss_battle_telemetry_ineligible(0, BOSS_BATTLE_ATTEMPT_CHEAT_USED, 0, 1) == BOSS_BATTLE_INELIGIBLE_CHEAT_USED);
    CHECK(boss_battle_telemetry_ineligible(0, 0, 1, 0) == BOSS_BATTLE_INELIGIBLE_TIMING_UNKNOWN);
    CHECK(boss_battle_telemetry_ineligible(0, 0, 0, 0) == 0);
    CHECK(std::string(boss_battle_telemetry_reason_name(BOSS_BATTLE_INELIGIBLE_CHEAT_USED)) == "cheat_used");
}

void TestModes() {
    Reset();
    Fight(Start(1), BOSS_BATTLE_TELEMETRY_WIN);
    CHECK(captured.finished.size() == 1);
    const BossBattleTelemetryAttempt& solo = captured.finished[0];
    CHECK(solo.mode == BOSS_BATTLE_TELEMETRY_MODE_SOLO && solo.humans == 1 && solo.npcs == 0);
    CHECK(solo.role == BOSS_BATTLE_TELEMETRY_ROLE_NONE && solo.encounter[0] == 0 && solo.difficulty == 1);
    CHECK(std::string(solo.boss) == "harpy" && solo.class_index == 3 && solo.level == 25);

    Reset();
    Fight(Start(3), BOSS_BATTLE_TELEMETRY_DEATH);
    CHECK(captured.finished[0].mode == BOSS_BATTLE_TELEMETRY_MODE_SOLO_NPC && captured.finished[0].npcs == 2);

    Reset();
    game.seat = 1;
    Fight(Start(2), BOSS_BATTLE_TELEMETRY_WIN);
    CHECK(captured.finished[0].mode == BOSS_BATTLE_TELEMETRY_MODE_LOCAL_COOP && captured.finished[0].humans == 2 &&
          captured.finished[0].npcs == 0);

    Reset();
    game.seat = -1;
    Fight(Start(2), BOSS_BATTLE_TELEMETRY_WIN);
    CHECK(captured.finished[0].mode == BOSS_BATTLE_TELEMETRY_MODE_UNKNOWN && captured.finished[0].humans == -1);

    Reset();
    game.online = {1, BOSS_BATTLE_TELEMETRY_ROLE_GUEST, 3, "00000000000012340000002a"};
    BossBattleTelemetryStart guest = Start(1);
    guest.remote_slots = 2;
    guest.party_slots = 4;
    Fight(guest, BOSS_BATTLE_TELEMETRY_WIN);
    const BossBattleTelemetryAttempt& online = captured.finished[0];
    CHECK(online.mode == BOSS_BATTLE_TELEMETRY_MODE_ONLINE_COOP && online.humans == 3 && online.npcs == 1);
    CHECK(online.role == BOSS_BATTLE_TELEMETRY_ROLE_GUEST && std::string(online.encounter) == "00000000000012340000002a");
    CHECK(online.difficulty == -1);

    // A host alone in its Boss Battle room plays solo; remote seats without a room view cannot be classified.
    Reset();
    game.online = {1, BOSS_BATTLE_TELEMETRY_ROLE_HOST, 1, "00000000000012340000002b"};
    Fight(Start(1), BOSS_BATTLE_TELEMETRY_WIN);
    CHECK(captured.finished[0].mode == BOSS_BATTLE_TELEMETRY_MODE_SOLO && captured.finished[0].encounter[0] == 0);
    Reset();
    BossBattleTelemetryStart stray = Start(1);
    stray.remote_slots = 1;
    stray.party_slots = 2;
    Fight(stray, BOSS_BATTLE_TELEMETRY_WIN);
    CHECK(captured.finished[0].mode == BOSS_BATTLE_TELEMETRY_MODE_UNKNOWN);
}

void TestOutcomesAndIds() {
    Reset();
    const BossBattleTelemetryStart start = Start(1);
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    CHECK(captured.started.size() == 1 && captured.finished.empty());
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_QUIT, 120, 2000, 3100);
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 130, 2100, 3200);
    boss_battle_telemetry_attempt_abandon();
    CHECK(captured.finished.size() == 1);
    const BossBattleTelemetryAttempt& a = captured.finished[0];
    CHECK(a.outcome == BOSS_BATTLE_TELEMETRY_QUIT && a.fight_ticks == 120 && a.fight_ms == 2000 && a.wall_ms == 2100);
    CHECK(std::string(a.id) == captured.started[0].id && std::string(a.attempt) == captured.started[0].attempt);
    CHECK(std::string(a.id) != a.attempt);

    // The session ends with the fight still open: an interrupted result without a time.
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    boss_battle_telemetry_attempt_abandon();
    CHECK(captured.finished.size() == 2 && captured.finished[1].outcome == BOSS_BATTLE_TELEMETRY_INTERRUPTED &&
          !captured.finished[1].timing_known);
    CHECK(std::string(captured.finished[1].attempt) != a.attempt);

    // A cancel before Playable never opened an attempt: nothing to report.
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_UNKNOWN, 0, 0, 0);
    CHECK(captured.finished.size() == 2);

    // Sharing off: nothing is built at all.
    boss_battle_telemetry_set_sink(nullptr);
    boss_battle_telemetry_attempt_begin(&start);
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 10, 10, 10);
    CHECK(captured.started.size() == 2 && captured.finished.size() == 2 && !boss_battle_telemetry_enabled());
}

void TestIntegrity() {
    for (int save : {0, 1, 2, 3, -1}) {
        Reset();
        game.save = save;
        Fight(Start(), BOSS_BATTLE_TELEMETRY_WIN);
        CHECK(captured.finished[0].save_integrity == save);
        CHECK((captured.finished[0].ineligible == 0) == (save == 0));
    }

    Reset();
    game.cheats = 1;
    Fight(Start(), BOSS_BATTLE_TELEMETRY_WIN);
    CHECK(captured.finished[0].attempt_flags & BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE);

    // Turned on mid-fight and off again before the win: the attempt stays ineligible.
    Reset();
    const BossBattleTelemetryStart start = Start();
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    boss_battle_telemetry_tick();
    game.cheats = 1;
    boss_battle_telemetry_tick();
    game.cheats = 0;
    for (int i = 0; i < 100; ++i) boss_battle_telemetry_tick();
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 102, 1700, 2800);
    CHECK(captured.finished[0].ineligible & BOSS_BATTLE_INELIGIBLE_CHEAT_ACTIVE);

    // A cheat that changed a value, from another thread, during the fight.
    Reset();
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    std::thread([] { boss_battle_telemetry_cheat_used(); }).join();
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 60, 1000, 2000);
    CHECK(captured.finished[0].ineligible & BOSS_BATTLE_INELIGIBLE_CHEAT_USED);

    // The next session starts clean; the campaign save's own flags are only read, never changed here.
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 60, 1000, 2000);
    CHECK(captured.finished[1].ineligible == 0 && game.save == 0);

    // The party was not seated yet when the session began.
    Reset();
    game.save = -1;
    boss_battle_telemetry_session_begin();
    game.save = 0;
    boss_battle_telemetry_attempt_begin(&start);
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 60, 1000, 2000);
    CHECK(captured.finished[0].save_integrity == 0 && captured.finished[0].ineligible == 0);

    // The character was not saved when the fight began and is when it ends: the result is read again at the end.
    Reset();
    game.save = -1;
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    game.save = 0;
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 60, 1000, 2000);
    CHECK(captured.finished[0].save_integrity == 0 && captured.finished[0].ineligible == 0);

    // Nobody can be told at the end, or a cheat changed a value during the fight: the result stays unranked.
    Reset();
    game.save = -1;
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 60, 1000, 2000);
    CHECK(captured.finished[0].ineligible == BOSS_BATTLE_INELIGIBLE_INTEGRITY_UNKNOWN);
    Reset();
    game.save = -1;
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    boss_battle_telemetry_cheat_used();
    game.save = 0;
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 60, 1000, 2000);
    CHECK(captured.finished[0].ineligible == BOSS_BATTLE_INELIGIBLE_CHEAT_USED);
}

// The engine runs a fixed number of simulation ticks per second whatever it draws (Native 120 FPS repeats a tick's
// frame, a capped rate presents fewer); the result counts ticks, so the same fight has the same time at every rate.
void TestTimingIndependentOfFrameRate() {
    const int rates[] = {30, 60, 90, 120, 144, 165, 240, 1000};
    std::set<uint32_t> times;
    for (const int fps : rates) {
        Reset();
        const BossBattleTelemetryStart start = Start();
        boss_battle_telemetry_session_begin();
        boss_battle_telemetry_attempt_begin(&start);
        uint32_t ticks = 0;
        int sim = 0;
        for (int frame = 0; frame < fps * 75; ++frame) {
            sim += 60;
            while (sim >= fps) {
                sim -= fps;
                ++ticks;
                boss_battle_telemetry_tick();
            }
        }
        boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, ticks, ticks * 1000 / 60, start.host_ms + 75000);
        times.insert(captured.finished[0].fight_ms);
    }
    CHECK(times.size() == 1 && *times.begin() == 75000);
}

void TestFightAll() {
    Reset();
    boss_battle_telemetry_run_begin();
    const char* bosses[] = {"harpy", "wyvern", "doom_beetle"};
    for (int i = 0; i < 3; ++i) {
        BossBattleTelemetryStart start = Start(1, bosses[i]);
        start.fight_all = 1;
        start.run_position = i;
        game.cheats = i == 1;
        Fight(start, i < 2 ? BOSS_BATTLE_TELEMETRY_WIN : BOSS_BATTLE_TELEMETRY_DEATH);
        game.cheats = 0;
    }
    boss_battle_telemetry_run_end(BOSS_BATTLE_TELEMETRY_RUN_DEATH, 2, 20000);
    CHECK(captured.finished.size() == 3 && captured.runs.size() == 1);
    const std::string run = captured.runs[0].run;
    for (int i = 0; i < 3; ++i) CHECK(run == captured.finished[i].run && captured.finished[i].run_position == i);
    CHECK(std::string(captured.finished[0].attempt) != captured.finished[1].attempt);
    CHECK(captured.runs[0].outcome == BOSS_BATTLE_TELEMETRY_RUN_DEATH && captured.runs[0].cleared == 2);
    CHECK(captured.runs[0].ineligible & BOSS_BATTLE_INELIGIBLE_CHEAT_ACTIVE);
    boss_battle_telemetry_run_end(BOSS_BATTLE_TELEMETRY_RUN_CLEAR, 20, 1);
    CHECK(captured.runs.size() == 1);

    // A clean full run, and a technical stop that only knows its end is unknown.
    boss_battle_telemetry_run_begin();
    BossBattleTelemetryStart start = Start();
    start.fight_all = 1;
    Fight(start, BOSS_BATTLE_TELEMETRY_WIN);
    boss_battle_telemetry_run_end(BOSS_BATTLE_TELEMETRY_RUN_CLEAR, 20, 900000);
    CHECK(captured.runs.size() == 2 && captured.runs[1].ineligible == 0 && captured.runs[1].combat_ms == 900000);
    boss_battle_telemetry_run_begin();
    boss_battle_telemetry_run_abort();
    CHECK(captured.runs.size() == 3 && captured.runs[2].outcome == BOSS_BATTLE_TELEMETRY_RUN_UNKNOWN && captured.runs[2].cleared == -1);

    // A single boss outside a run carries no run.
    Fight(Start(), BOSS_BATTLE_TELEMETRY_WIN);
    CHECK(captured.finished.back().run[0] == 0 && captured.finished.back().run_position == -1);
}

void TestJson() {
    Reset();
    game.online = {1, BOSS_BATTLE_TELEMETRY_ROLE_HOST, 2, "000000000000123400000001"};
    Fight(Start(1, "demon_king"), BOSS_BATTLE_TELEMETRY_WIN);
    const Json e = bt::AttemptJson(captured.finished[0], "1.6.0");
    CHECK(e["kind"].as_string() == "attempt" && e["format"].as_int() == 1 && e["boss"].as_string() == "demon_king");
    CHECK(e["class"].as_string() == "dwarf" && e["difficulty"].as_string() == "hard" && e["level"].as_int() == 25);
    CHECK(e["mode"].as_string() == "online_coop" && e["role"].as_string() == "host" && e["humans"].as_int() == 2);
    CHECK(e["outcome"].as_string() == "win" && e["timing"].as_int() == 1 && e["fight_ms"].as_int() == 10000);
    CHECK(e["eligible"].as_bool() && e["ineligible"].size() == 0 && e["integrity"].as_int() == 0);
    const std::set<std::string> allowed = {"id", "kind", "attempt", "run", "run_position", "boss", "npcs", "encounter", "outcome",
                                           "timing", "fight_ticks", "fight_ms", "wall_ms", "format", "class", "level",
                                           "difficulty", "mode", "humans", "role", "integrity", "attempt_flags", "eligible",
                                           "ineligible", "version"};
    for (const auto& [key, value] : e.members()) CHECK(allowed.count(key));

    Reset();
    game.save = -1;
    game.online = {1, BOSS_BATTLE_TELEMETRY_ROLE_GUEST, 2, "000000000000123400000001"};
    Fight(Start(1, "kraken"), BOSS_BATTLE_TELEMETRY_DEATH);
    const Json g = bt::AttemptJson(captured.finished[0], "1.6.0");
    CHECK(g["difficulty"].is_null() && g["integrity"].is_null() && !g["eligible"].as_bool());
    CHECK(g["ineligible"].items().size() == 1 && g["ineligible"].items()[0].as_string() == "integrity_unknown");
}

bt::Queue MakeQueue(const fs::path& dir, uint64_t account = 42) {
    return bt::Queue(dir / bt::kQueueFile, account);
}

Json Event(const std::string& id, const char* outcome = "win") {
    Json e = Json::Object();
    e.set("id", id);
    e.set("kind", "attempt");
    e.set("outcome", outcome);
    return e;
}

std::string Id(int n) {
    char text[33];
    std::snprintf(text, sizeof(text), "%032x", n);
    return text;
}

void TestQueue() {
    TempDir dir;
    const uint64_t day = 24ull * 3600 * 1000, t0 = 1'800'000'000'000ull;
    {
        bt::Queue q = MakeQueue(dir.path());
        CHECK(q.Load(t0) == 0 && q.Pending() == 0);
        q.Open(Event(Id(1), "interrupted"), t0);
        q.Finish(Event(Id(2)), t0);
        CHECK(q.Pending() == 1 && q.Batch(t0).size() == 1);
        CHECK(q.Save());
    }
    {
        // A crash left attempt 1 open: the next start reports it as interrupted.
        bt::Queue q = MakeQueue(dir.path());
        CHECK(q.Load(t0 + 5000) == 0);
        CHECK(q.Pending() == 2);
        const std::vector<Json> batch = q.Batch(t0 + 5000);
        CHECK(batch.size() == 2 && batch[0]["outcome"].as_string() == "interrupted" && batch[0]["age_ms"].as_int() == 5000);
        q.Remove(Id(1));
        q.Remove(Id(2));
        CHECK(q.Pending() == 0);
        q.Open(Event(Id(3), "interrupted"), t0);
        q.Finish(Event(Id(3), "death"), t0 + 10);
        CHECK(q.entries().size() == 1 && q.Pending() == 1 && q.Batch(t0)[0]["outcome"].as_string() == "death");
        q.Save();
    }
    {
        // Another identity never sends this account's results.
        bt::Queue other = MakeQueue(dir.path(), 77);
        CHECK(other.Load(t0) == 1 && other.Pending() == 0 && !fs::exists(dir.path() / bt::kQueueFile));
    }
    {
        bt::Queue q = MakeQueue(dir.path());
        q.Finish(Event(Id(4)), t0);
        q.Finish(Event(Id(5)), t0 + 13 * day + 1);
        CHECK(q.Batch(t0 + 13 * day + 2).size() == 1);
        CHECK(q.Pending() == 1);
        for (int i = 0; i < int(bt::kQueueMax) + 25; ++i) q.Finish(Event(Id(100 + i)), t0 + 13 * day + 1);
        CHECK(q.entries().size() == bt::kQueueMax);
        CHECK(q.Batch(t0 + 13 * day + 2).size() == bt::kBatchMax);
        q.Save();
        bt::Queue later = MakeQueue(dir.path());
        CHECK(later.Load(t0 + 30 * day) == bt::kQueueMax && later.Pending() == 0);
    }
    {
        std::ofstream(dir.path() / bt::kQueueFile, std::ios::binary) << "garbage\n";
        bt::Queue q = MakeQueue(dir.path());
        q.Load(t0);
        CHECK(q.Pending() == 0);
    }
}

struct Lobby {
    std::vector<std::vector<Json>> sent;
    std::vector<bt::Delivery::Kind> script; // answers in order; kAnswered acknowledges everything
    std::set<std::string> stored, reject;
    size_t calls = 0;

    bt::Delivery operator()(const std::vector<Json>& events) {
        sent.push_back(events);
        bt::Delivery d;
        d.kind = calls < script.size() ? script[calls] : bt::Delivery::Kind::kAnswered;
        ++calls;
        if (d.kind != bt::Delivery::Kind::kAnswered) {
            d.error = "offline";
            return d;
        }
        for (const Json& e : events) {
            const std::string id = e["id"].as_string();
            const bool bad = reject.count(id) != 0;
            d.results.push_back({id, bad ? "rejected" : stored.insert(id).second ? "accepted" : "duplicate", bad ? "malformed" : ""});
        }
        return d;
    }
};

BossBattleTelemetryAttempt Attempt(int n, BossBattleTelemetryOutcome outcome = BOSS_BATTLE_TELEMETRY_WIN) {
    BossBattleTelemetryAttempt a{};
    std::snprintf(a.id, sizeof(a.id), "%032x", n);
    std::snprintf(a.attempt, sizeof(a.attempt), "%032x", n + 1000);
    a.boss = "harpy";
    a.class_index = 0;
    a.level = 10;
    a.difficulty = 0;
    a.mode = BOSS_BATTLE_TELEMETRY_MODE_SOLO;
    a.humans = 1;
    a.outcome = outcome;
    a.timing_known = 1;
    return a;
}

void TestSender() {
    TempDir dir;
    uint64_t now = 1'800'000'000'000ull;
    auto lobby = std::make_shared<Lobby>();
    lobby->script = {bt::Delivery::Kind::kFailed, bt::Delivery::Kind::kFailed, bt::Delivery::Kind::kLimited};
    bt::Queue queue = MakeQueue(dir.path());
    queue.Load(now);
    bt::Sender sender(std::move(queue), [lobby](const std::vector<Json>& e) { return (*lobby)(e); }, "1.6.0", [&] { return now; });

    // Nothing waiting: the lobby is never contacted. An open attempt is not a result yet.
    sender.Step();
    sender.Started(Attempt(1));
    sender.Step();
    CHECK(lobby->sent.empty() && sender.pending() == 0);

    sender.Finished(Attempt(1));
    sender.Step();
    CHECK(lobby->sent.size() == 1 && sender.pending() == 1 && sender.next_try_ms() == now + bt::kRetryFirstMs);
    now += 1000;
    sender.Step();
    CHECK(lobby->sent.size() == 1);
    now += bt::kRetryFirstMs;
    sender.Step();
    CHECK(lobby->sent.size() == 2 && sender.next_try_ms() == now + 2 * bt::kRetryFirstMs);
    now += 2 * bt::kRetryFirstMs;
    sender.Step();
    CHECK(lobby->sent.size() == 3 && sender.next_try_ms() == now + 4 * bt::kRetryFirstMs);
    now += 4 * bt::kRetryFirstMs;
    sender.Step();
    CHECK(lobby->sent.size() == 4 && sender.pending() == 0);
    // Each retry carried the same event id, so the lobby can only count it once.
    for (const auto& batch : lobby->sent) CHECK(batch.size() == 1 && batch[0]["id"].as_string() == Id(1));
    CHECK(lobby->sent[3][0]["age_ms"].as_int() == int64_t(1000 + 7 * bt::kRetryFirstMs));

    // A resend of an already delivered result is acknowledged as a duplicate and forgotten; a refused one is dropped.
    lobby->reject.insert(Id(2));
    sender.Finished(Attempt(1));
    sender.Finished(Attempt(2));
    sender.Step();
    CHECK(sender.pending() == 0 && lobby->stored.size() == 1);

    // Backoff is bounded.
    auto down = std::make_shared<Lobby>();
    down->script.assign(40, bt::Delivery::Kind::kFailed);
    bt::Queue q2 = MakeQueue(dir.path(), 43);
    q2.Load(now);
    bt::Sender slow(std::move(q2), [down](const std::vector<Json>& e) { return (*down)(e); }, "1.6.0", [&] { return now; });
    slow.Finished(Attempt(3));
    for (int i = 0; i < 20; ++i) {
        slow.Step();
        now = slow.next_try_ms();
    }
    CHECK(down->sent.size() == 20 && slow.next_try_ms() - now == 0);
    slow.Step();
    CHECK(slow.next_try_ms() - now == bt::kRetryMaxMs && slow.pending() == 1);

    // An older lobby without the capability: kept, retried rarely.
    auto old = std::make_shared<Lobby>();
    old->script = {bt::Delivery::Kind::kUnsupported};
    bt::Queue q3 = MakeQueue(dir.path(), 44);
    q3.Load(now);
    bt::Sender legacy(std::move(q3), [old](const std::vector<Json>& e) { return (*old)(e); }, "1.6.0", [&] { return now; });
    legacy.Finished(Attempt(4));
    legacy.Step();
    CHECK(legacy.pending() == 1 && legacy.next_try_ms() == now + bt::kRetryMaxMs);

    // A large backlog goes in batches.
    auto fine = std::make_shared<Lobby>();
    bt::Queue q4 = MakeQueue(dir.path(), 45);
    q4.Load(now);
    bt::Sender backlog(std::move(q4), [fine](const std::vector<Json>& e) { return (*fine)(e); }, "1.6.0", [&] { return now; });
    for (int i = 0; i < 45; ++i) backlog.Finished(Attempt(500 + i));
    backlog.Step();
    CHECK(fine->sent.size() == 3 && fine->sent[0].size() == bt::kBatchMax && backlog.pending() == 0);
}

void TestSenderThread() {
    TempDir dir;
    auto lobby = std::make_shared<Lobby>();
    std::atomic<int> sends{0};
    bt::Queue queue = MakeQueue(dir.path());
    queue.Load(0);
    auto sender = std::make_shared<bt::Sender>(std::move(queue), [lobby, &sends](const std::vector<Json>& e) {
        ++sends;
        return (*lobby)(e);
    }, "1.6.0", nullptr);
    sender->StartThread();
    bt::Install(sender);
    CHECK(boss_battle_telemetry_enabled());
    boss_battle_telemetry_reset();
    const BossBattleTelemetryStart start = Start();
    boss_battle_telemetry_session_begin();
    boss_battle_telemetry_attempt_begin(&start);
    boss_battle_telemetry_attempt_end(BOSS_BATTLE_TELEMETRY_WIN, 60, 1000, 2000);
    for (int i = 0; i < 200 && sender->pending() + (sends.load() ? 0 : 1); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(sends.load() >= 1 && sender->pending() == 0);
    bt::Install(nullptr);
    CHECK(!boss_battle_telemetry_enabled());
}

struct LocalPlayer {
    int known = 1, klass = 2, level = 31;
} local;

int LocalPlayerProbe(int* class_index, int* level) {
    *class_index = local.klass;
    *level = local.level;
    return local.known;
}

std::vector<BossBattleTelemetryStage> stages;
void StageFinished(const BossBattleTelemetryStage* s) { stages.push_back(*s); }

void ResetStages() {
    Reset();
    stages.clear();
    local = LocalPlayer{};
    const BossBattleTelemetrySink sink = {Started, Finished, RunFinished, NewId, StageFinished};
    boss_battle_telemetry_set_sink(&sink);
    const BossBattleTelemetryProbes probes = {CheatsActive, CharacterIntegrity, SeatHuman, LocalPlayerProbe};
    boss_battle_telemetry_set_probes(&probes);
}

// A stage opens on its first frame away from town and ends only at the game's stage-end act, whose kind is the outcome.
void TestStages() {
    constexpr int kTownRound = 9;
    ResetStages();
    for (int i = 0; i < 5; ++i) boss_battle_telemetry_scene(2, 3, 0);
    boss_battle_telemetry_scene(5, 3, 0);
    for (int i = 0; i < 5; ++i) boss_battle_telemetry_scene(5, 3, 0);
    CHECK(stages.size() == 1 && stages[0].outcome == BOSS_BATTLE_STAGE_CLEAR && stages[0].round == 3);
    CHECK(stages[0].class_index == 2 && stages[0].level == 31 && stages[0].ineligible == 0);

    // Game over, then the pause menu's leave kind: one result each.
    boss_battle_telemetry_scene(2, 4, 0);
    boss_battle_telemetry_scene(5, 4, 3);
    boss_battle_telemetry_scene(2, 5, 0);
    boss_battle_telemetry_scene(5, 5, 0x11);
    CHECK(stages.size() == 3 && stages[1].outcome == BOSS_BATTLE_STAGE_FAIL && stages[2].outcome == BOSS_BATTLE_STAGE_LEFT);

    // Town and a stage left without its stage-end act (title, crash) report nothing.
    boss_battle_telemetry_scene(2, kTownRound, 0);
    boss_battle_telemetry_scene(5, kTownRound, 0);
    boss_battle_telemetry_scene(2, 6, 0);
    boss_battle_telemetry_scene(2, kTownRound, 0);
    boss_battle_telemetry_scene(5, 6, 0);
    CHECK(stages.size() == 3);

    // A cheat on for one frame, or one used once, keeps the whole stage off the boards even when turned off before the end.
    boss_battle_telemetry_scene(2, 7, 0);
    game.cheats = 1;
    boss_battle_telemetry_scene(2, 7, 0);
    game.cheats = 0;
    boss_battle_telemetry_scene(5, 7, 0);
    CHECK(stages.size() == 4 && (stages[3].ineligible & BOSS_BATTLE_INELIGIBLE_CHEAT_ACTIVE));
    boss_battle_telemetry_scene(2, 8, 0);
    boss_battle_telemetry_cheat_used();
    boss_battle_telemetry_scene(5, 8, 0);
    CHECK(stages.size() == 5 && (stages[4].ineligible & BOSS_BATTLE_INELIGIBLE_CHEAT_USED));
    boss_battle_telemetry_scene(2, 10, 0);
    boss_battle_telemetry_scene(5, 10, 0);
    CHECK(stages.size() == 6 && stages[5].ineligible == 0);

    // The save's integrity is read when the stage opens; an Editor-marked or unknown save never ranks.
    game.save = 2;
    boss_battle_telemetry_scene(2, 11, 0);
    game.save = 0;
    boss_battle_telemetry_scene(5, 11, 0);
    CHECK(stages.size() == 7 && (stages[6].ineligible & BOSS_BATTLE_INELIGIBLE_SAVE_EDITOR));
    local.known = 0;
    boss_battle_telemetry_scene(2, 12, 0);
    boss_battle_telemetry_scene(5, 12, 0);
    CHECK(stages.size() == 8 && stages[7].class_index == -1 && stages[7].level == 0);

    // Player 1 not seated on the first frame: the integrity is read again at the end; marks seen at the start stay.
    game.save = -1;
    boss_battle_telemetry_scene(2, 13, 0);
    game.save = 0;
    boss_battle_telemetry_scene(5, 13, 0);
    CHECK(stages.size() == 9 && stages[8].save_integrity == 0 && stages[8].ineligible == 0);
    game.save = -1;
    boss_battle_telemetry_scene(2, 14, 0);
    boss_battle_telemetry_scene(5, 14, 0);
    CHECK(stages.size() == 10 && stages[9].ineligible == BOSS_BATTLE_INELIGIBLE_INTEGRITY_UNKNOWN);
    game.save = 0;

    const Json json = bt::StageJson(stages[0], "1.6.0");
    CHECK(json["kind"].as_string() == "stage" && json["outcome"].as_string() == "clear" && json["round"].as_int() == 3);
    CHECK(json["class"].as_string() == "elf" && json["level"].as_int() == 31 && json["eligible"].as_bool());

    // Without a sink nothing is tracked.
    boss_battle_telemetry_set_sink(nullptr);
    boss_battle_telemetry_scene(2, 3, 0);
    boss_battle_telemetry_scene(5, 3, 0);
    CHECK(stages.size() == 10);
}

void TestTrophyEvents() {
    const Json trophy = bt::TrophyJson(Id(1), "NPWR12345_00", 7, 4, 0, 0, "1.6.0");
    CHECK(trophy["kind"].as_string() == "trophy" && trophy["grade"].as_string() == "bronze" && trophy["trophy"].as_int() == 7);
    CHECK(trophy["eligible"].as_bool() && trophy["integrity"].as_int() == 0);
    const Json flagged = bt::TrophyJson(Id(2), "NPWR12345_00", 0, 1, 1, 0, "1.6.0");
    CHECK(flagged["grade"].as_string() == "platinum" && !flagged["eligible"].as_bool());
    CHECK(bt::TrophyJson(Id(3), "NPWR12345_00", 1, 9, -1, 0, "1.6.0")["grade"].as_string() == "unknown");
    const Json set = bt::TrophySetJson(Id(4), "NPWR12345_00", 49, 0, "1.6.0");
    CHECK(set["kind"].as_string() == "trophy_set" && set["trophies"].as_int() == 49);
    // Leaderboards-only events need publication: statistics alone never send them.
    CHECK(bt::Wanted(trophy, bt::Consent{false, true}) && !bt::Wanted(trophy, bt::Consent{true, false}));
    CHECK(bt::Wanted(flagged, bt::Consent{false, true}));
    Json queued = set;
    queued.set("share", true);
    queued.set("publish", true);
    CHECK(!bt::Narrow(queued, bt::Consent{true, false}));
}

// Statistics and Leaderboards are separate consents, stamped on each result when it is recorded and never widened later.
void TestConsent() {
    TempDir dir;
    uint64_t now = 1'800'000'000'000ull;
    auto lobby = std::make_shared<Lobby>();
    lobby->script.assign(10, bt::Delivery::Kind::kFailed);
    const auto send = [lobby](const std::vector<Json>& e) { return (*lobby)(e); };

    // Online Play on, Statistics off: only eligible wins and runs, marked for publication only.
    boss_battle_telemetry_set_frames_per_tick(2);
    {
        bt::Queue queue = MakeQueue(dir.path(), 50);
        queue.Load(now);
        bt::Sender sender(std::move(queue), send, "1.6.0", [&] { return now; }, bt::Consent{false, true});
        sender.Started(Attempt(1));
        BossBattleTelemetryAttempt cheated = Attempt(2);
        cheated.ineligible = BOSS_BATTLE_INELIGIBLE_CHEAT_USED;
        sender.Finished(cheated);
        sender.Finished(Attempt(3, BOSS_BATTLE_TELEMETRY_DEATH));
        sender.Finished(Attempt(4));
        BossBattleTelemetryRun run{};
        std::snprintf(run.id, sizeof(run.id), "%032x", 5);
        std::snprintf(run.run, sizeof(run.run), "%032x", 6);
        run.outcome = BOSS_BATTLE_TELEMETRY_RUN_DEATH;
        sender.RunFinished(run);
        sender.Step();
        CHECK(sender.pending() == 2 && sender.queue().entries().size() == 2);
        for (const auto& entry : sender.queue().entries()) {
            CHECK(!entry.event["share"].as_bool(true) && entry.event["publish"].as_bool());
            CHECK(entry.event["frames_per_tick"].as_int() == 2);
        }
    }
    boss_battle_telemetry_set_frames_per_tick(1);
    // Online Play off, Statistics on: everything for statistics, nothing published.
    {
        bt::Queue queue = MakeQueue(dir.path(), 51);
        queue.Load(now);
        bt::Sender sender(std::move(queue), send, "1.6.0", [&] { return now; }, bt::Consent{true, false});
        sender.Started(Attempt(10));
        sender.Finished(Attempt(11, BOSS_BATTLE_TELEMETRY_DEATH));
        sender.Step();
        CHECK(sender.queue().entries().size() == 2 && sender.pending() == 1);
        for (const auto& entry : sender.queue().entries()) {
            CHECK(entry.event["share"].as_bool() && !entry.event["publish"].as_bool(true));
            CHECK(entry.event["frames_per_tick"].as_int() == 1);
        }
    }
    // A result recorded with both on, then read back after one consent was withdrawn, loses that consent; a result left
    // with neither is dropped. A Lote 2 result (no flags) is a statistic and never becomes a published one.
    const auto stored = [&](uint64_t account) {
        fs::remove(dir.path() / bt::kQueueFile);
        bt::Queue q = MakeQueue(dir.path(), account);
        q.Load(now);
        Json win = Event(Id(20));
        win.set("eligible", true);
        win.set("share", true);
        win.set("publish", true);
        Json death = Event(Id(21), "death");
        death.set("eligible", true);
        death.set("share", true);
        death.set("publish", true);
        Json old = Event(Id(22));
        old.set("eligible", true);
        q.Finish(win, now);
        q.Finish(death, now);
        q.Finish(old, now);
        q.Open(Event(Id(23), "interrupted"), now);
        CHECK(q.Save());
    };
    stored(60);
    {
        bt::Queue q = MakeQueue(dir.path(), 60);
        CHECK(q.Load(now, bt::Consent{false, true}) == 3);
        CHECK(q.entries().size() == 1 && q.entries()[0].event["id"].as_string() == Id(20));
        CHECK(!q.entries()[0].event["share"].as_bool(true) && q.entries()[0].event["publish"].as_bool());
    }
    stored(60);
    {
        bt::Queue q = MakeQueue(dir.path(), 60);
        CHECK(q.Load(now, bt::Consent{true, false}) == 0 && q.entries().size() == 4);
        for (const auto& entry : q.entries()) CHECK(!entry.event["publish"].as_bool(true) && entry.event["share"].as_bool());
    }
    stored(60);
    {
        bt::Queue q = MakeQueue(dir.path(), 60);
        CHECK(q.Load(now, bt::Consent{false, false}) == 4 && q.entries().empty());
    }
}

void TestCombatBatchRetry() {
    TempDir dir;
    const auto file = dir.path() / "combat.dat";
    const bt::Consent publish{false, true}, share{true, false};
    uint64_t now = 1'800'000'000'000ull;
    auto batch = Json::Object();
    batch.set("kind", "combat");
    batch.set("id", Id(1));
    {
        bt::Sender sender(bt::Queue(file, 50), [](const auto&) { return bt::Delivery{}; },
                          "1.6.0", [&] { return now; }, publish);
        sender.Publish(batch);
        sender.Step();
        CHECK(sender.pending() == 1 && sender.next_try_ms() == now + bt::kRetryFirstMs);
    }
    bt::Queue queue(file, 50);
    CHECK(queue.Load(now, share) == 1 && queue.Pending() == 0);
    CHECK(queue.Load(now, publish) == 0 && queue.Pending() == 1);
    now += bt::kRetryFirstMs;
    bt::Sender sender(std::move(queue), [&](const auto& events) {
        CHECK(events.size() == 1 && events[0]["id"].as_string() == Id(1));
        CHECK(events[0]["publish"].as_bool() && !events[0]["share"].as_bool(true));
        bt::Delivery answer;
        answer.kind = bt::Delivery::Kind::kAnswered;
        answer.results.push_back({Id(1), "duplicate", ""});
        return answer;
    }, "1.6.0", [&] { return now; }, publish);
    sender.Step();
    CHECK(sender.pending() == 0);
    bt::Queue restored(file, 50);
    CHECK(restored.Load(now, publish) == 0 && restored.Pending() == 0);
}

} // namespace

int main() {
    TestEligibility();
    TestModes();
    TestOutcomesAndIds();
    TestIntegrity();
    TestTimingIndependentOfFrameRate();
    TestFightAll();
    TestJson();
    TestQueue();
    TestSender();
    TestSenderThread();
    TestConsent();
    TestCombatBatchRetry();
    TestStages();
    TestTrophyEvents();
    if (failures) {
        std::printf("%d Boss Battle telemetry check(s) failed\n", failures);
        return 1;
    }
    std::puts("Boss Battle telemetry tests passed");
    return 0;
}
