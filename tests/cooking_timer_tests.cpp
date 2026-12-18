// Stop Cooking Timer: the held decrement on a camp laid out in host memory with the verified offsets, driven through the
// real AI Cooking camp manager handler and the real decrement handler; the site on the six real executables and relocated
// fixtures; refusals and overlap. A pass here does not prove the game's camp.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <unistd.h>

#include "ai_cooking.h"
#include "cooking_timer.h"
#include "guest_hook.h"

namespace fs = std::filesystem;

namespace {

int g_checks = 0, g_failures = 0;
std::vector<std::string> g_failed; // printed at the end: stdout may be redirected when a check fails
#define CHECK(condition)                                                                     \
    do {                                                                                     \
        ++g_checks;                                                                          \
        if (!(condition)) {                                                                  \
            ++g_failures;                                                                    \
            g_failed.push_back("FAIL line " + std::to_string(__LINE__) + ": " + #condition); \
        }                                                                                    \
    } while (0)

// stdout goes to a scratch file under the system temp folder while the handlers log; only that file is removed.
struct Quiet {
    fs::path dir;
    int saved = -1;
    Quiet() {
        const fs::path temp = fs::weakly_canonical(fs::temp_directory_path());
        dir = temp / ("dcp_cooking_timer_test_" + std::to_string(::getpid()));
        std::error_code ec;
        fs::create_directories(dir, ec);
        std::fflush(stdout);
        saved = ::dup(1);
        if (!std::freopen((dir / "log.txt").string().c_str(), "w", stdout)) saved = -1;
    }
    std::string Text() {
        std::fflush(stdout);
        std::ifstream in(dir / "log.txt");
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    ~Quiet() {
        std::fflush(stdout);
        if (saved >= 0) {
            ::dup2(saved, 1);
            ::close(saved);
        }
        std::error_code ec;
        const fs::path temp = fs::weakly_canonical(fs::temp_directory_path(), ec);
        const fs::path canonical = fs::weakly_canonical(dir, ec);
        if (ec || canonical.parent_path() != temp || canonical.filename().string().rfind("dcp_cooking_timer_test_", 0) != 0) return;
        fs::remove(canonical / "log.txt", ec);
        fs::remove(canonical, ec);
    }
};

template <typename T>
void Put(std::vector<uint8_t>& block, size_t at, T value) {
    if (at + sizeof(value) > block.size()) std::abort();
    std::memcpy(block.data() + at, &value, sizeof(value));
}

template <typename T>
T Get(const std::vector<uint8_t>& block, size_t at) {
    T value;
    if (at + sizeof(value) > block.size()) std::abort();
    std::memcpy(&value, block.data() + at, sizeof(value));
    return value;
}

uint64_t Address(const std::vector<uint8_t>& block) { return uint64_t(uintptr_t(block.data())); }

enum { SEAT_EMPTY = -1, SEAT_LOCAL = 0, SEAT_REMOTE = 1 };

// A camp as the manager frame reads it (US 1.00 offsets, the same in every supported build's camp code).
struct Camp {
    std::vector<uint8_t> manager = std::vector<uint8_t>(0xc00), owner = std::vector<uint8_t>(0x4420),
                         units = std::vector<uint8_t>(0x420), game = std::vector<uint8_t>(0x120),
                         party = std::vector<uint8_t>(0x9000), ui = std::vector<uint8_t>(0x740),
                         timer = std::vector<uint8_t>(0x620), other = std::vector<uint8_t>(0x620);
    explicit Camp(int frames = 5999) {
        Put(manager, 0x1e0, Address(owner));
        Put(owner, 0x998, Address(units));
        Put(owner, 0x4418, int32_t(0));
        Put(units, 0x20, Address(game));
        Put(game, 0x80, Address(party));
        Put(game, 0xa8, Address(ui));
        Put(ui, 0x738, Address(timer));
        for (int seat = 0; seat < 4; ++seat) Seat(seat, seat ? SEAT_EMPTY : SEAT_LOCAL);
        Frames(frames);
        Put(other, 0x610, int32_t(600));
    }
    void Seat(int seat, int kind, int ai = 0) {
        const size_t record = 0xa8 + size_t(seat) * 0x23b0;
        Put(party, record + 0x21e0, int32_t(kind));
        Put(party, record + 0x21e4, int32_t(ai));
    }
    void Frames(int frames) { Put(timer, 0x610, int32_t(frames)); }
    int Frames() const { return Get<int32_t>(timer, 0x610); }
    void Paused(int paused) { timer[0x614] = uint8_t(paused); }
    void Phase(int phase) { manager[0x5c] = uint8_t(phase); }
    // The camp manager frame through AI Cooking's real handler; it reports the camp to Stop Cooking Timer.
    void ManagerFrame() {
        GuestRegs regs{};
        regs.rdi = Address(manager);
        ai_cooking_run_handler_for_tests(AI_COOK_SITE_MANAGER_FRAME, &regs);
    }
};

// The native timer update (0x4c1f90 in US 1.00) around the real decrement handler.
bool TimerUpdate(std::vector<uint8_t>& timer) {
    const int32_t frames = Get<int32_t>(timer, 0x610);
    if (timer[0x614] || frames <= 0) return false;
    GuestRegs regs{};
    regs.rbx = Address(timer);
    regs.rax = 0xdead'beef'0000'0000ull | uint32_t(frames);
    regs.rcx = 0x1234;
    GuestRegs before = regs;
    cooking_timer_run_hook_for_tests(&regs);
    before.rax = regs.rax;
    CHECK(std::memcmp(&before, &regs, sizeof(regs)) == 0); // only eax may change
    CHECK(regs.skip == 0);
    uint32_t eax = uint32_t(regs.rax);
    if (eax) Put(timer, 0x610, int32_t(--eax));
    return true;
}

// One game frame: the manager frame, then the timer update (the order does not change the result).
void Frame(Camp& camp, bool manager_first = true) {
    if (manager_first) camp.ManagerFrame();
    TimerUpdate(camp.timer);
    if (!manager_first) camp.ManagerFrame();
}

// The camp reader takes every seat's cursor from the units block, so the block must hold all four slots.
void CursorSlotsTest() {
    Quiet quiet;
    ai_cooking_select_build_for_tests("CUSA10454-1.00");
    for (int seat = -1; seat < 4; ++seat) {
        Camp camp;
        std::vector<uint8_t> cursor(0x3920), controller(0xb28);
        Put(cursor, 0x9b8, Address(controller));
        if (seat >= 0) Put(camp.units, 0x1a0 + size_t(seat) * 0x20, Address(cursor));
        auto world = std::make_unique<AiCookWorld>();
        CHECK(ai_cooking_read_camp_for_tests(Address(camp.manager), world.get()));
        for (int other = 0; other < 4; ++other) CHECK((world->seats[other].has_cursor != 0) == (other == seat));
    }
}

int g_assists = 0;
void CountAssist() { ++g_assists; }

void Select(const char* game, int online = 0) {
    ai_cooking_select_build_for_tests(game);
    ai_cooking_set_enabled(0);
    ai_cooking_set_camp_observer(cooking_timer_camp_frame);
    ai_cooking_set_time_frozen_query(cooking_timer_holding);
    cooking_timer_select_build_for_tests(game, online);
    cooking_timer_set_assist_observer(CountAssist);
    cooking_timer_set_enabled(0);
    g_assists = 0;
}

void OffPreservesOriginalTest() {
    Quiet quiet;
    Select("CUSA10454-1.00");
    Camp camp;
    for (int f = 0; f < 120; ++f) Frame(camp);
    CHECK(camp.Frames() == 5999 - 120);
    CHECK(g_assists == 0);
    CookingTimerCamp state;
    cooking_timer_camp_state(&state);
    CHECK(state.timer == Address(camp.timer) && !state.held && state.held_frames == 0 && !state.assisted);
}

void OnHoldsOnlyTheDecrementTest() {
    for (const bool manager_first : {true, false}) {
        Quiet quiet;
        Select("CUSA10454-1.00");
        Camp camp;
        for (int f = 0; f < 60; ++f) Frame(camp, manager_first);
        cooking_timer_set_enabled(1);
        const int frozen = camp.Frames();
        for (int f = 0; f < 600; ++f) Frame(camp, manager_first);
        CHECK(camp.Frames() == frozen);
        CHECK(camp.timer[0x614] == 0); // the camp's pause flag is never used
        CHECK(g_assists == 1);
        // Other timers of the same class keep counting.
        for (int f = 0; f < 30; ++f) TimerUpdate(camp.other);
        CHECK(Get<int32_t>(camp.other, 0x610) == 600 - 30);
        cooking_timer_set_enabled(0);
        for (int f = 0; f < 90; ++f) Frame(camp, manager_first);
        CHECK(camp.Frames() == frozen - 90); // resumes from the held value, nothing added or reset
        CookingTimerCamp state;
        cooking_timer_camp_state(&state);
        CHECK(state.frozen_at == frozen && state.resumed_at == frozen && state.held_frames == 600 && state.assisted);
        const std::string log = quiet.Text();
        CHECK(log.find("countdown frozen at") != std::string::npos && log.find("countdown resumes from") != std::string::npos);
    }
}

void ActivationBeforeCampAndRepeatedTogglesTest() {
    Quiet quiet;
    Select("CUSA07001-1.03");
    cooking_timer_set_enabled(1);
    Camp camp;
    camp.Paused(1); // the camp opens paused; the countdown starts with the cooking
    for (int f = 0; f < 30; ++f) Frame(camp);
    CHECK(camp.Frames() == 5999 && g_assists == 0); // enabled but never used: no assistance
    camp.Paused(0);
    for (int f = 0; f < 30; ++f) Frame(camp);
    CHECK(camp.Frames() == 5999 && g_assists == 1);
    int expected = 5999;
    for (int round = 0; round < 6; ++round) {
        cooking_timer_set_enabled(round & 1);
        for (int f = 0; f < 10; ++f) Frame(camp);
        if (!(round & 1)) expected -= 10;
        CHECK(camp.Frames() == expected);
    }
    CHECK(g_assists == 1); // once per camp
}

void TutorialsWindowsAndPhasesTest() {
    Quiet quiet;
    Select("CUSA10209-1.00");
    Camp camp;
    cooking_timer_set_enabled(1);
    camp.Paused(1); // tutorial or message window: the game itself stops the countdown
    for (int f = 0; f < 50; ++f) Frame(camp);
    CHECK(camp.Frames() == 5999 && g_assists == 0);
    camp.Paused(0);
    camp.Phase(1); // outside the cooking phase the decrement is never held
    for (int f = 0; f < 5; ++f) Frame(camp);
    CHECK(camp.Frames() == 5994 && g_assists == 0);
    camp.Phase(0);
    for (int f = 0; f < 5; ++f) Frame(camp);
    CHECK(camp.Frames() == 5994 && g_assists == 1);
}

void FinishedTimerAndEarlyEndTest() {
    Quiet quiet;
    Select("CUSA10454-1.01");
    Camp camp(3);
    for (int f = 0; f < 10; ++f) Frame(camp);
    CHECK(camp.Frames() == 0);
    cooking_timer_set_enabled(1);
    for (int f = 0; f < 10; ++f) Frame(camp);
    CHECK(camp.Frames() == 0 && g_assists == 0); // a finished countdown is never revived
    Camp held;
    for (int f = 0; f < 10; ++f) Frame(held);
    CHECK(held.Frames() == 5999);
    held.Frames(0); // the camp's own "rest time zero" ends it while held
    for (int f = 0; f < 10; ++f) Frame(held);
    CHECK(held.Frames() == 0);
    CHECK(quiet.Text().find("camp countdown ended at 0 frames") != std::string::npos);
}

void DifferentCampsTest() {
    Quiet quiet;
    Select("CUSA07001-1.00");
    cooking_timer_set_enabled(1);
    std::vector<std::unique_ptr<Camp>> camps; // kept alive so no camp reuses another's timer address
    for (int n = 0; n < 3; ++n) {
        Camp& camp = *camps.emplace_back(std::make_unique<Camp>());
        for (int f = 0; f < 20; ++f) Frame(camp);
        CHECK(camp.Frames() == 5999);
        CookingTimerCamp state;
        cooking_timer_camp_state(&state);
        CHECK(state.timer == Address(camp.timer) && state.held_frames == 20);
    }
    CHECK(g_assists == 3); // each camp reports its own assistance
}

void AiCompanionCookingTest() {
    for (const int ai : {0, 1}) {
        Quiet quiet;
        Select("CUSA10454-1.00");
        ai_cooking_set_enabled(ai);
        Camp camp;
        camp.Seat(1, SEAT_LOCAL, 1);
        camp.Seat(2, SEAT_LOCAL, 1);
        cooking_timer_set_enabled(1);
        for (int f = 0; f < 40; ++f) Frame(camp);
        CHECK(camp.Frames() == 5999 && g_assists == 1);
        CHECK(ai_cooking_enabled() == ai); // the AI setting is neither read nor changed
        ai_cooking_set_enabled(0);
    }
}

void LocalAndOnlineTest() {
    {
        Quiet quiet;
        Select("CUSA10454-1.00");
        Camp camp;
        camp.Seat(1, SEAT_LOCAL);
        camp.Seat(2, SEAT_LOCAL);
        camp.Seat(3, SEAT_LOCAL);
        cooking_timer_set_enabled(1);
        for (int f = 0; f < 40; ++f) Frame(camp);
        CHECK(camp.Frames() == 5999 && g_assists == 1); // four local players on one device
    }
    {
        Quiet quiet;
        Select("CUSA10454-1.00");
        Camp camp;
        camp.Seat(1, SEAT_REMOTE);
        cooking_timer_set_enabled(1);
        for (int f = 0; f < 40; ++f) Frame(camp);
        CHECK(camp.Frames() == 5999 - 40 && g_assists == 0);
        CHECK(quiet.Text().find("a remote player is seated") != std::string::npos);
    }
    {
        Quiet quiet;
        Select("CUSA10454-1.00", 1);
        Camp camp;
        cooking_timer_set_enabled(1);
        for (int f = 0; f < 40; ++f) Frame(camp);
        CHECK(camp.Frames() == 5999 - 40 && g_assists == 0);
    }
    {
        // A camp frame that no longer matches the timer (another object at the address, or a stale report) holds nothing.
        Quiet quiet;
        Select("CUSA10454-1.00");
        Camp camp;
        cooking_timer_set_enabled(1);
        camp.ManagerFrame();
        camp.Frames(4000);
        TimerUpdate(camp.timer);
        CHECK(camp.Frames() == 3999 && g_assists == 0);
    }
}

int FrozenSeenByAi(Camp& camp) {
    camp.ManagerFrame();
    return ai_cooking_camp_time_frozen_for_tests();
}

// The AI Cooking time limits follow the countdown actually being held, not the setting.
void AiTimeIntegrationTest() {
    {
        Quiet quiet;
        Select("CUSA10454-1.00");
        Camp camp;
        CHECK(FrozenSeenByAi(camp) == 0); // Off
        cooking_timer_set_enabled(1);
        CHECK(FrozenSeenByAi(camp) == 1 && g_assists == 0); // the AI sees it before any decrement; no assistance yet
        TimerUpdate(camp.timer);
        CHECK(camp.Frames() == 5999 && g_assists == 1);
        cooking_timer_set_enabled(0);
        CHECK(FrozenSeenByAi(camp) == 0); // the limits return on the next camp frame
        for (int n = 0; n < 5; ++n) {
            cooking_timer_set_enabled(n & 1);
            CHECK(FrozenSeenByAi(camp) == (n & 1));
        }
        camp.Frames(0);
        cooking_timer_set_enabled(1);
        CHECK(FrozenSeenByAi(camp) == 0); // an ended countdown is not revived
    }
    {
        // On, but the hook is not installed (unsupported build or no camp sites): nothing is frozen.
        Quiet quiet;
        Select("CUSA10454-1.00");
        cooking_timer_select_build_for_tests("CUSA99999-1.00", 0);
        Camp camp;
        cooking_timer_set_enabled(1);
        CHECK(FrozenSeenByAi(camp) == 0);
        for (int f = 0; f < 10; ++f) Frame(camp);
        CHECK(camp.Frames() == 5999 - 10 && g_assists == 0);
    }
    {
        Quiet quiet;
        Select("CUSA10454-1.00", 1); // Online Play
        Camp camp;
        cooking_timer_set_enabled(1);
        CHECK(FrozenSeenByAi(camp) == 0);
    }
    {
        Quiet quiet;
        Select("CUSA10454-1.00");
        Camp remote;
        remote.Seat(1, SEAT_REMOTE);
        cooking_timer_set_enabled(1);
        CHECK(FrozenSeenByAi(remote) == 0);
        Camp resting;
        resting.Phase(1);
        CHECK(FrozenSeenByAi(resting) == 0); // not the cooking phase
    }
    {
        // Independence: either setting alone.
        for (const int ai : {0, 1}) {
            Quiet quiet;
            Select("CUSA10454-1.00");
            ai_cooking_set_enabled(ai);
            Camp camp;
            cooking_timer_set_enabled(1);
            CHECK(FrozenSeenByAi(camp) == 1);
            cooking_timer_set_enabled(0);
            CHECK(FrozenSeenByAi(camp) == 0 && ai_cooking_enabled() == ai);
            ai_cooking_set_enabled(0);
        }
    }
}

const char* const kAllBuilds[] = {"CUSA10454-1.00", "CUSA10454-1.01", "CUSA07001-1.00", "CUSA07001-1.02",
                                  "CUSA07001-1.03", "CUSA10209-1.00", "CUSA10209-1.02", "CUSA10487-1.03"};

struct Row {
    Row() = default;
    explicit Row(const char* key) : game(key) {}
    const char* game = nullptr;
    std::string evidence = "no image";
    int site = -1, fingerprint = -1, hook = -1, held = -1;
};
Row g_rows[8];
bool g_require_images = false;

Row& RowOf(const char* game) {
    for (Row& row : g_rows)
        if (row.game && !std::strcmp(row.game, game)) return row;
    std::abort();
}

std::vector<uint8_t> ReadFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

struct Patchable {
    std::vector<uint8_t> memory;
    uint64_t size = 0;
    explicit Patchable(const std::vector<uint8_t>& image) : memory(image.size() + 0x10000), size(image.size()) {
        std::memcpy(memory.data(), image.data(), image.size());
    }
    uint8_t* stubs() { return memory.data() + size; }
};

template <typename F>
int Section(F&& run) {
    const int failures = g_failures;
    const bool ok = run();
    return ok && g_failures == failures;
}

// The located site on a real or relocated image, the refusals around it and an install next to AI Cooking's hooks.
bool InstallChecks(const std::vector<uint8_t>& image, const char* game, uint32_t expected) {
    CookingTimerSite site;
    const char* why = cooking_timer_locate(image.data(), image.size(), game, &site);
    CHECK(why == nullptr && (!expected || site.site == expected));
    if (why) {
        std::printf("Stop Cooking Timer: %s: %s\n", game, why);
        return false;
    }
    static const uint8_t kDecrement[] = {0xff, 0xc8, 0x89, 0x83, 0x10, 0x06, 0x00, 0x00};
    CHECK(std::memcmp(site.original, kDecrement, sizeof(kDecrement)) == 0);
    // Fingerprints: one changed byte anywhere in the window refuses the build; a copy elsewhere makes it ambiguous.
    for (const int64_t delta : {-0x4d, -0x2f, 0x0, 0x9, 0x28}) {
        std::vector<uint8_t> changed = image;
        changed[size_t(int64_t(site.site) + delta)] ^= 0x01;
        CookingTimerSite out;
        CHECK(cooking_timer_locate(changed.data(), changed.size(), game, &out) != nullptr);
    }
    std::vector<uint8_t> twice = image;
    twice.insert(twice.end(), image.begin() + int64_t(site.site) - 0x4d, image.begin() + int64_t(site.site) + 0x50);
    CookingTimerSite out;
    const char* doubled = cooking_timer_locate(twice.data(), twice.size(), game, &out);
    CHECK(doubled && std::strstr(doubled, "more than once"));
    // AI Cooking's camp hooks first, as the loader orders them: the sites never share bytes.
    AiCookSites camp_sites;
    const char* camp_why = ai_cooking_locate(image.data(), image.size(), game, &camp_sites);
    Patchable copy(image);
    const std::vector<uint8_t> pristine = copy.memory;
    {
        Quiet quiet;
        CHECK(!cooking_timer_install(copy.memory.data(), copy.size, 0, game, 1, 1, &site, nullptr, copy.stubs(), 0x10000));
        CHECK(!cooking_timer_install(copy.memory.data(), copy.size, 0, game, 0, 0, &site, nullptr, copy.stubs(), 0x10000));
        CHECK(!cooking_timer_install(copy.memory.data(), copy.size, 0, game, 0, 1, nullptr, "why", copy.stubs(), 0x10000));
        CHECK(!cooking_timer_install(copy.memory.data(), copy.size, 0, "CUSA99999-1.00", 0, 1, &site, nullptr, copy.stubs(), 0x10000));
        CHECK(!cooking_timer_install(copy.memory.data(), copy.size, 0, game, 0, 1, &site, nullptr, copy.stubs(), 8));
        CHECK(copy.memory == pristine && !cooking_timer_available());
        if (!camp_why) {
            for (int i = 0; i < AI_COOK_SITE_COUNT; ++i)
                CHECK(camp_sites.sites[i] + 8 <= site.site || site.site + COOKING_TIMER_SITE_LENGTH <= camp_sites.sites[i]);
            CHECK(ai_cooking_install(copy.memory.data(), copy.size, 0, game, 0, &camp_sites, nullptr,
                                     copy.stubs() + guest_hook_stub_size(), 0x10000 - guest_hook_stub_size()));
        }
        CHECK(cooking_timer_install(copy.memory.data(), copy.size, 0, game, 0, 1, &site, nullptr, copy.stubs(),
                                    guest_hook_stub_size()));
        CHECK(cooking_timer_available());
        CHECK(quiet.Text().find("Online Play") != std::string::npos);
    }
    const uint8_t* patched = copy.memory.data() + site.site;
    CHECK(patched[0] == 0xe9 && patched[5] == 0x90 && patched[6] == 0x90 && patched[7] == 0x90);
    {
        Quiet quiet;
        // The same site again (a second module or a second install) no longer holds the original bytes.
        CHECK(!cooking_timer_install(copy.memory.data(), copy.size, 0, game, 0, 1, &site, nullptr,
                                     copy.stubs() + 0x8000, 0x1000));
    }
    const std::vector<uint8_t> after(copy.memory.begin(), copy.memory.begin() + int64_t(copy.size));
    CHECK(cooking_timer_locate(after.data(), after.size(), game, &out) != nullptr);
    ai_cooking_select_build_for_tests(nullptr);
    return true;
}

bool HeldDecrement(const char* game) {
    Quiet quiet;
    Select(game);
    Camp camp;
    cooking_timer_set_enabled(1);
    for (int f = 0; f < 20; ++f) Frame(camp);
    const bool held = camp.Frames() == 5999;
    cooking_timer_set_enabled(0);
    for (int f = 0; f < 20; ++f) Frame(camp);
    CHECK(held && camp.Frames() == 5979);
    return held && camp.Frames() == 5979;
}

void SiteTests() {
    for (int i = 0; i < 8; ++i) g_rows[i] = Row(kAllBuilds[i]);
    for (const char* game : kAllBuilds) CHECK(cooking_timer_stub_bytes(game) == guest_hook_stub_size());
    CHECK(cooking_timer_stub_bytes(nullptr) == 0 && cooking_timer_stub_bytes("CUSA99999-1.00") == 0);
    std::vector<uint8_t> blank(0x100000, 0xcc);
    for (const char* game : kAllBuilds) {
        CookingTimerSite site;
        CHECK(cooking_timer_locate(blank.data(), blank.size(), game, &site) != nullptr);
    }
    CookingTimerSite site;
    CHECK(cooking_timer_locate(blank.data(), blank.size(), "CUSA99999-1.00", &site) != nullptr);
    const fs::path folder = fs::path(DCP_SOURCE_DIR) / "build" / "research" / "archaeology" / "img";
    const struct {
        const char* file;
        const char* game;
        uint32_t site;
    } images[] = {{"us100.img", "CUSA10454-1.00", 0x4c1fdd}, {"ru101.img", "CUSA10454-1.01", 0x4c1fdd},
                  {"jp100.img", "CUSA07001-1.00", 0x4c022d}, {"jp102.img", "CUSA07001-1.02", 0x4c065d},
                  {"jp103.img", "CUSA07001-1.03", 0x4c071d}, {"hk100.img", "CUSA10209-1.00", 0x4c039d}};
    std::map<std::string, std::vector<uint8_t>> loaded;
    for (const auto& r : images) {
        Row& row = RowOf(r.game);
        const std::vector<uint8_t> bytes = ReadFile(folder / r.file);
        if (bytes.empty()) {
            row.evidence = std::string(r.file) + " missing";
            continue;
        }
        row.evidence = "real executable";
        CookingTimerSite found;
        row.site = Section([&] {
            CHECK(cooking_timer_build_known(r.game));
            return cooking_timer_locate(bytes.data(), bytes.size(), r.game, &found) == nullptr && found.site == r.site;
        });
        row.fingerprint = Section([&] {
            // Another build's pinned site refuses this image when the sites differ.
            for (const auto& o : images)
                if (o.site != r.site) {
                    CookingTimerSite other;
                    const char* why = cooking_timer_locate(bytes.data(), bytes.size(), o.game, &other);
                    CHECK(why && std::strstr(why, "not where"));
                }
            return true;
        });
        row.hook = Section([&] { return InstallChecks(bytes, r.game, r.site); });
        loaded[r.file] = bytes;
        std::printf("LOCAL-IMAGE|%s|%s|timer decrement 0x%x\n", r.file, r.game, found.site);
    }
    const struct {
        const char* game;
        const char* file;
        const char* source_game;
        size_t shift;
    } synthetic[] = {{"CUSA10209-1.02", "hk100.img", "CUSA10209-1.00", 0x40}, {"CUSA10487-1.03", "us100.img", "CUSA10454-1.00", 0x10}};
    for (const auto& s : synthetic) {
        Row& row = RowOf(s.game);
        CHECK(!cooking_timer_build_known(s.game));
        if (!loaded.count(s.file)) continue;
        std::vector<uint8_t> moved(s.shift, 0xcc);
        moved.insert(moved.end(), loaded[s.file].begin(), loaded[s.file].end());
        row.evidence = std::string("synthetic fixture (") + s.file + " relocated)";
        CookingTimerSite base, found;
        cooking_timer_locate(loaded[s.file].data(), loaded[s.file].size(), s.source_game, &base);
        row.site = Section([&] {
            return cooking_timer_locate(moved.data(), moved.size(), s.game, &found) == nullptr && found.site == base.site + s.shift;
        });
        row.fingerprint = Section([&] {
            CookingTimerSite pinned;
            const char* why = cooking_timer_locate(moved.data(), moved.size(), s.source_game, &pinned);
            CHECK(why && std::strstr(why, "not where"));
            return true;
        });
        row.hook = Section([&] { return InstallChecks(moved, s.game, 0); });
    }
    if (loaded.empty()) std::puts("NO_EXECUTABLE: the timer locator was not run on the research images");
    for (Row& row : g_rows) row.held = Section([&] { return HeldDecrement(row.game); });
}

const char* Verdict(int result) { return result < 0 ? "NOT RUN" : result ? "PASS" : "FAIL"; }

void PrintMatrix() {
    if (g_require_images)
        for (const Row& row : g_rows) CHECK(row.site == 1 && row.fingerprint == 1 && row.hook == 1 && row.held == 1);
    std::puts("COOKING-TIMER-MATRIX|build|evidence|site|fingerprint|install|held decrement");
    for (const Row& row : g_rows)
        std::printf("COOKING-TIMER-MATRIX|%s|%s|%s|%s|%s|%s\n", row.game, row.evidence.c_str(), Verdict(row.site),
                    Verdict(row.fingerprint), Verdict(row.hook), Verdict(row.held));
}

std::string Source(const char* path) {
    std::ifstream in(fs::path(DCP_SOURCE_DIR) / path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool Contains(const std::string& text, const char* needle) { return text.find(needle) != std::string::npos; }

// Windows, Linux and Android run the same installer, setting and runners.
void ParityTest() {
    const std::string loader = Source("src/loader.c"), android = Source("android/native/game_patches_android.c");
    for (const std::string* boot : {&loader, &android}) {
        CHECK(Contains(*boot, "cooking_timer_locate(") && Contains(*boot, "cooking_timer_install("));
        CHECK(Contains(*boot, "ai_cooking_set_camp_observer(cooking_timer_camp_frame);"));
        CHECK(Contains(*boot, "ai_cooking_set_time_frozen_query(cooking_timer_holding);"));
        CHECK(Contains(*boot, "cooking_timer_set_assist_observer(runtime_cheat_used_party);"));
        CHECK(Contains(*boot, "DCP_GPU_FEATURE_STOP_COOKING_TIMER"));
    }
    CHECK(Contains(android, "SHARED(\"cooking_timer_install\", \"Stop Cooking Timer\")"));
    CHECK(Contains(Source("android/native/CMakeLists.txt"), "${root}/src/cooking_timer.c"));
    CHECK(Contains(Source("android/native/game_settings_android.cpp"), "values.stop_cooking_timer"));
    CHECK(Contains(Source("tools/build.sh"), "--cooking) cooking=1"));
    CHECK(Contains(Source("tools/test.ps1"), "[switch]$Cooking"));
    CHECK(Contains(Source("gpu/shim/dcp_options_menu.cpp"), "cooking_timer_set_enabled(DcpSettings::Get().stop_cooking_timer"));
}

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) g_require_images |= !std::strcmp(argv[i], "--require-images");
    CursorSlotsTest();
    OffPreservesOriginalTest();
    OnHoldsOnlyTheDecrementTest();
    ActivationBeforeCampAndRepeatedTogglesTest();
    TutorialsWindowsAndPhasesTest();
    FinishedTimerAndEarlyEndTest();
    DifferentCampsTest();
    AiCompanionCookingTest();
    LocalAndOnlineTest();
    AiTimeIntegrationTest();
    SiteTests();
    ParityTest();
    PrintMatrix();
    for (const std::string& line : g_failed) std::puts(line.c_str());
    std::printf("GROUP|cooking-timer|%s\n", g_failures ? "FAIL" : "PASS");
    std::printf("Cooking timer tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
