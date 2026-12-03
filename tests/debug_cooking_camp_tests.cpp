// DEBUG_SAULO: the temporary Cooking Camp entry. Headless: hotkeys, the one-shot press, camp choice, adventurer
// generation with none in the save, the party plan, isolation order, repeated sessions, failures and timeouts on fake
// game memory, and the hook sites against synthetic and local US 1.00 images. No game, no window.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "boss_battle.h"
#include "cooking_capture.h"
#include "debug_cooking_camp.h"
#include "guest_hook.h"

namespace fs = std::filesystem;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                             \
    do {                                                             \
        ++g_checks;                                                  \
        if (!(condition)) {                                          \
            ++g_failures;                                            \
            std::printf("FAIL line %d: %s\n", __LINE__, #condition); \
        }                                                            \
    } while (0)

using Bytes = std::vector<uint8_t>;

// Boss Battle's guard as the tests see it: begin keeps the play data, end puts it back.
struct Guard {
    int active = 0, begins = 0, ends = 0, begin_result = 1;
    Bytes* play = nullptr;
    Bytes snapshot;
    std::vector<std::string> order;
} g_guard;

}  // namespace

extern "C" {
const BossBattleInnEntry boss_battle_inn_entry = {"round/Town00.brb", 2, 0, "Inn"};
int boss_battle_session_active(void) { return g_guard.active; }
int boss_battle_debug_session_begin(void) {
    if (!g_guard.begin_result || g_guard.active) return 0;
    g_guard.active = 1;
    ++g_guard.begins;
    g_guard.snapshot = *g_guard.play;
    g_guard.order.push_back("begin");
    return 1;
}
void boss_battle_debug_session_end(void) {
    if (!g_guard.active) return;
    *g_guard.play = g_guard.snapshot;
    g_guard.active = 0;
    ++g_guard.ends;
    g_guard.order.push_back("end");
}
}

namespace {

constexpr uint64_t kImageBytes = 18841696;
constexpr uint64_t kEntry = 0x54c690;
constexpr uint32_t kVoiceCueSite = 0x378862, kVoiceCueLength = 6;
constexpr uint32_t kTownReturnSite = 0x4300ef, kTownReturnLength = 5;

void SetEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1); else unsetenv(name);
#endif
}

std::string ReadText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

size_t Occurrences(const std::string& text, const std::string& needle) {
    size_t count = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++count;
    return count;
}

bool ReadBootImage(const fs::path& path, Bytes* image) {
    std::ifstream in(path, std::ios::binary);
    auto read64 = [&in]() {
        uint64_t value = 0;
        in.read(reinterpret_cast<char*>(&value), 8);
        return value;
    };
    char magic[8] = {};
    in.read(magic, 8);
    if (!in || std::memcmp(magic, "DCPBOOT1", 8) != 0) return false;
    const uint64_t size = read64();
    read64();
    const uint64_t segments = read64(), relocations = read64(), imports = read64();
    read64();
    for (int i = 0; i < 5; ++i) read64();
    const uint64_t modules = read64();
    for (uint64_t i = 0; i < modules * 7; ++i) read64();
    const uint64_t bindings = read64();
    for (uint64_t i = 0; i < bindings * 3 + segments * 3; ++i) read64();
    in.seekg(static_cast<std::streamoff>(imports * 128 + relocations * 32), std::ios::cur);
    image->resize(size);
    in.read(reinterpret_cast<char*>(image->data()), static_cast<std::streamsize>(size));
    return static_cast<bool>(in);
}

Bytes Synthetic() {
    Bytes image(kImageBytes, 0x90);
    const DebugCookingSite* sites = nullptr;
    const size_t count = debug_cooking_camp_sites(&sites);
    for (size_t i = 0; i < count; ++i) std::memcpy(image.data() + sites[i].offset, sites[i].original, sites[i].length);
    const struct {
        uint32_t at;
        Bytes bytes;
    } planted[] = {
        {0x3ac840, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28, 0xe8}},
        {0x89020, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x58, 0x23}},
        {0x81810, {0x0f, 0xb6, 0x87, 0x15, 0xeb, 0x20, 0x00}},
        {0x81980, {0x8a, 0x87, 0x14, 0xeb, 0x20, 0x00, 0xc3}},
        {0x8bc50, {0x83, 0xfe, 0x03, 0x77, 0x34, 0x39, 0x17}},
        {0x8bd10, {0x83, 0xfe, 0x03, 0x77, 0x07, 0x48, 0x63, 0xc6}},
    };
    for (const auto& item : planted) std::memcpy(image.data() + item.at, item.bytes.data(), item.bytes.size());
    const char* rounds[] = {"round/Camp_A.brb", "round/Camp_B.brb", "round/Camp_C.brb"};
    const uint32_t at[] = {0x6a9eff, 0x6a9f15, 0x6a9f26};
    const uint32_t counts[] = {15, 13, 17};
    for (int i = 0; i < 3; ++i) {
        std::memcpy(image.data() + at[i], rounds[i], 17);
        std::memcpy(image.data() + 0x6a98e8 + 4 * i, &counts[i], 4);
    }
    const int32_t rel = static_cast<int32_t>(0x30c70 - (0x430eae + 5));
    std::memcpy(image.data() + 0x430eae + 1, &rel, sizeof(rel));
    return image;
}

void ParsingTests() {
    CHECK(debug_cooking_camp_enabled("1"));
    CHECK(!debug_cooking_camp_enabled(nullptr) && !debug_cooking_camp_enabled("") && !debug_cooking_camp_enabled("A") &&
          !debug_cooking_camp_enabled("0") && !debug_cooking_camp_enabled("11"));
    const int ctrl = DEBUG_COOKING_MOD_CTRL, other = DEBUG_COOKING_MOD_OTHER;
    CHECK(debug_cooking_camp_hotkey(61, ctrl) == 0 && debug_cooking_camp_hotkey(62, ctrl) == 1 &&
          debug_cooking_camp_hotkey(63, ctrl) == 2);
    CHECK(debug_cooking_camp_hotkey(61, 0) == -1 && debug_cooking_camp_hotkey(62, 0) == -1 && debug_cooking_camp_hotkey(63, 0) == -1);
    CHECK(debug_cooking_camp_hotkey(61, ctrl | other) == -1 && debug_cooking_camp_hotkey(61, other) == -1);
    CHECK(debug_cooking_camp_hotkey(60, ctrl) == DEBUG_COOKING_SOLO && debug_cooking_camp_hotkey(64, ctrl) == -1);
    CHECK(debug_cooking_camp_hotkey(60, 0) == -1 && debug_cooking_camp_hotkey(60, ctrl | other) == -1 &&
          debug_cooking_camp_hotkey(59, ctrl) == -1);
    CHECK(debug_cooking_tutorial_keep("1") && !debug_cooking_tutorial_keep(nullptr) && !debug_cooking_tutorial_keep("") &&
          !debug_cooking_tutorial_keep("0") && !debug_cooking_tutorial_keep("11"));
    CHECK(debug_cooking_boss_route(nullptr) == 1 && debug_cooking_boss_route("") == 1 && debug_cooking_boss_route("1") == 1);
    CHECK(debug_cooking_boss_route("2") == 2 && debug_cooking_boss_route("0") == 0 && debug_cooking_boss_route("x") == 1);
    const int expected[9] = {2, 1, 1, 1, 1, 2, 1, 2, 1};
    for (int round = 0; round < 9; ++round) {
        CHECK(debug_cooking_boss_value(round, 1) == expected[round]);
        CHECK(debug_cooking_boss_value(round, 0) == 0);
    }
    CHECK(debug_cooking_boss_value(6, 2) == 2 && debug_cooking_boss_value(8, 2) == 2 && debug_cooking_boss_value(0, 2) == 2);
    CHECK(debug_cooking_boss_value(9, 1) == 0 && debug_cooking_boss_value(-1, 1) == 0);
}

// Bare F4 belongs to Boss Battle and F5 and F6 are free, so the debug keys need Ctrl on all three.
void HotkeyConflictTests() {
    const fs::path root = DCP_SOURCE_DIR;
    const std::string overlay = ReadText(root / "gpu/shim/dcp_overlay.cpp");
    CHECK(Occurrences(overlay, "kBossBattleQuitKey = SDL_SCANCODE_F4") == 1);
    CHECK(Occurrences(overlay, "kBossBattleQuitModifiers = SDL_KMOD_ALT | SDL_KMOD_CTRL") == 1);
    CHECK(Occurrences(overlay, "debug_cooking_camp_key(") == 1);
    CHECK(overlay.find("DebugCookingKey(event)") < overlay.find("boss_battle_quit_key(event.key.repeat"));
    CHECK(Occurrences(overlay, "SDL_SCANCODE_F5") == 0);
    CHECK(Occurrences(overlay, "DEBUG_COOKING_SOLO_SCANCODE == SDL_SCANCODE_F3") == 1);
    // Bare F3 toggles Ping only while Online Play is on; the debug camp is offline only and takes Ctrl+F3 alone.
    const std::string ping = ReadText(root / "gpu/shim/dcp_ping.h");
    CHECK(ping.find("kPingKey = SDL_SCANCODE_F3") != std::string::npos && ping.find("scancode == kPingKey && online") != std::string::npos);
    const char* others[] = {"src/dcp_keys.c", "gpu/shim/dcp_ping.h", "gpu/shim/dcp_options_menu.h", "gpu/shim/dcp_settings.h"};
    for (const char* name : others) {
        const std::string text = ReadText(root / name);
        CHECK(!text.empty());
        CHECK(text.find("SDL_SCANCODE_F4") == std::string::npos);
        CHECK(text.find("SDL_SCANCODE_F5") == std::string::npos);
        CHECK(text.find("SDL_SCANCODE_F6") == std::string::npos);
    }
}

void PickTests() {
    int picked[3] = {};
    CHECK(debug_cooking_camp_pick(nullptr, 0, 0, picked, 3) == 0);
    const DebugCookingAdventurer mixed[] = {{16, 0, 5}, {17, 0, 5}, {18, 1, 5}, {19, 2, 5}, {20, 3, 5}, {21, 3, 5}};
    CHECK(debug_cooking_camp_pick(mixed, 6, 0, picked, 3) == 3);
    CHECK(mixed[picked[0]].class_index == 1 && mixed[picked[1]].class_index == 2 && mixed[picked[2]].class_index == 3);
    CHECK(debug_cooking_camp_distinct(mixed, 6, 0) == 3 && debug_cooking_camp_distinct(mixed, 6, 1) == 3);
    CHECK(debug_cooking_camp_distinct(mixed, 2, 0) == 0 && debug_cooking_camp_distinct(nullptr, 0, 0) == 0);
    const DebugCookingAdventurer same[] = {{16, 3, 5}, {17, 3, 5}, {18, 3, 5}, {19, 3, 5}};
    CHECK(debug_cooking_camp_pick(same, 4, 3, picked, 3) == 3);
    CHECK(picked[0] != picked[1] && picked[1] != picked[2] && picked[0] != picked[2]);
    const DebugCookingAdventurer bad[] = {{16, -1, 0}, {17, 9, 0}};
    CHECK(debug_cooking_camp_pick(bad, 2, 0, picked, 3) == 0);
}

// Fake game memory: the context, the party, the scene and a play data block with no recruited adventurer.
constexpr size_t kPlayBytes = 0xaf8d4;
constexpr size_t kListAt = 0xa480, kPlanAt = 0xaf1e4, kRecord = 0x21d0;
constexpr int kLeadClass = 3, kLeadLevel = 20;

struct World {
    Bytes play = Bytes(kPlayBytes, 0), party = Bytes(0xa8 + 4 * 0x23b0 + 0x100, 0), context = Bytes(0x400, 0),
          scene = Bytes(0x9500, 0);
    int generated = 0, generate_fails = 0;
    int inn_parties = 0, requests = 0;
    std::vector<int> classes_to_generate = {3, 0, 0, 1, 2, 4, 5};
    int last_level = -1, last_tier = -1;
    int32_t plan_at_party[4] = {};
    uint8_t ai_at_party[4] = {};
    std::string last_round;
    int last_stage = 0, last_entry = 0;
    World() { Reset(); }
    void Reset() {
        std::fill(play.begin(), play.end(), 0);
        for (int i = 0; i < 0x4a; ++i) {
            uint8_t* record = play.data() + kListAt + i * kRecord;
            const int32_t id = i;
            std::memcpy(record + 0x1f6c, &id, 4);
            record[0x27] = 0xff;
        }
        uint8_t* lead = play.data() + kListAt;
        lead[0x27] = kLeadClass;
        lead[0x26] = kLeadLevel;
        const int32_t ids[4] = {0, -1, -1, -1};
        std::memcpy(play.data() + kPlanAt, ids, sizeof(ids));
        for (int seat = 0; seat < 4; ++seat) {
            const int32_t none = -1;
            std::memcpy(party.data() + 0xa8 + seat * 0x23b0 + 0x21e0, &none, 4);
        }
        const uint64_t party_at = reinterpret_cast<uint64_t>(party.data()), save = 0x1234;
        std::memcpy(context.data() + 0x80, &party_at, 8);
        std::memcpy(context.data() + 0xe8, &save, 8);
        std::fill(scene.begin(), scene.end(), 0);
        generated = generate_fails = inn_parties = requests = 0;
        classes_to_generate = {3, 0, 0, 1, 2, 4, 5};
    }
    uint8_t* Plan() { return play.data() + kPlanAt; }
    int32_t PlanId(int i) { int32_t v; std::memcpy(&v, Plan() + 4 * i, 4); return v; }
    uint64_t Scene() { return reinterpret_cast<uint64_t>(scene.data()); }
    int32_t Block(int round) { int32_t v; std::memcpy(&v, scene.data() + 0x93b0 + 8 * round, 4); return v; }
    int ListClass(int index) { return play.data()[kListAt + index * kRecord + 0x27]; }
} g_world;

uint8_t* GUEST_HOOK_ABI FakePlayData(uint64_t) { return g_world.play.data(); }
uint8_t GUEST_HOOK_ABI FakeTier(uint64_t) { return 2; }
int GUEST_HOOK_ABI FakeGenerate(uint8_t* list, uint64_t, int tier, int level, int) {
    if (g_world.generate_fails) return -1;
    for (int i = 0x10; i <= 0x2d; ++i) {
        uint8_t* record = list + i * kRecord;
        if (record[0x27] != 0xff) continue;
        record[0x27] = static_cast<uint8_t>(g_world.classes_to_generate[g_world.generated % g_world.classes_to_generate.size()]);
        record[0x26] = static_cast<uint8_t>(level);
        ++g_world.generated;
        g_world.last_level = level;
        g_world.last_tier = tier;
        return i;
    }
    return -1;
}
void GUEST_HOOK_ABI FakePlanId(uint8_t* plan, int index, int value) { std::memcpy(plan + 4 * index, &value, 4); }
void GUEST_HOOK_ABI FakePlanAi(uint8_t* plan, int index, int value) { plan[0x20 + index] = static_cast<uint8_t>(value); }
void GUEST_HOOK_ABI FakeInnParty(uint64_t) {
    ++g_world.inn_parties;
    for (int i = 0; i < 4; ++i) {
        g_world.plan_at_party[i] = g_world.PlanId(i);
        g_world.ai_at_party[i] = g_world.Plan()[0x20 + i];
    }
}
void GUEST_HOOK_ABI FakeRequest(uint64_t, const char* round, int stage, int entry, const char*, const uint8_t*, int force, int,
                                int, int, const void*) {
    ++g_world.requests;
    g_world.last_round = round;
    g_world.last_stage = stage;
    g_world.last_entry = entry;
    CHECK(force == 1);
}

DebugCookingFunctions Fakes() {
    return {FakeRequest, FakeInnParty, FakePlayData, FakeGenerate, FakeTier, FakePlanId, FakePlanAi};
}

DebugCookingInn InnFrame() {
    return {0xabc, reinterpret_cast<uint64_t>(g_world.context.data()), g_world.Scene(), 0x77, 0, 0, 0, 0};
}

int Tick(DebugCookingInn frame = InnFrame()) {
    return debug_cooking_camp_inn_frame(&frame);
}

bool Press(int camp) {
    return debug_cooking_camp_key(DEBUG_COOKING_FIRST_SCANCODE + camp, 0, DEBUG_COOKING_MOD_CTRL, 0) == 1;
}

void Arm() {
    const DebugCookingFunctions fakes = Fakes();
    debug_cooking_camp_arm(&fakes);
}

void Reset() {
    g_world.Reset();
    g_guard = Guard();
    g_guard.play = &g_world.play;
    SetEnv(DEBUG_COOKING_BOSS_ENV, "");
    Arm();
}

std::string State() { return debug_cooking_camp_state_name(); }

GuestRegs Regs() {
    GuestRegs regs;
    std::memset(&regs, 0, sizeof(regs));
    return regs;
}

void RunCampToLeave(int camp_round) {
    GuestRegs scene = Regs();
    debug_cooking_camp_handlers()[0](&scene);
    CHECK(State() == "in camp");
    GuestRegs next = Regs();
    const int32_t round = camp_round;
    std::memcpy(g_world.scene.data() + 0x108, &round, 4);
    next.rbx = g_world.Scene();
    next.rsi = 1;
    debug_cooking_camp_handlers()[8](&next);
    CHECK(next.rsi == reinterpret_cast<uint64_t>(boss_battle_inn_entry.round) && next.rdx == 2 && next.rcx == 0);
    CHECK(next.r8 == reinterpret_cast<uint64_t>(boss_battle_inn_entry.stage_name) && State() == "leaving");
}

// Memory that ends where an object does: any read past `size` bytes faults, as a read of a smaller message would.
class Guarded {
public:
    explicit Guarded(size_t size) {
#ifdef _WIN32
        SYSTEM_INFO info;
        GetSystemInfo(&info);
        page_ = info.dwPageSize;
        base_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * page_, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        DWORD old = 0;
        VirtualProtect(base_ + page_, page_, PAGE_NOACCESS, &old);
#else
        page_ = static_cast<size_t>(sysconf(_SC_PAGESIZE));
        base_ = static_cast<uint8_t*>(mmap(nullptr, 2 * page_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        mprotect(base_ + page_, page_, PROT_NONE);
#endif
        data_ = base_ + page_ - size;
        std::memset(data_, 0xcc, size);
    }
    ~Guarded() {
#ifdef _WIN32
        VirtualFree(base_, 0, MEM_RELEASE);
#else
        munmap(base_, 2 * page_);
#endif
    }
    uint8_t* data() { return data_; }
    uint64_t address() { return reinterpret_cast<uint64_t>(data_); }
private:
    uint8_t *base_ = nullptr, *data_ = nullptr;
    size_t page_ = 0;
};

// The crash of DCP-F7C291: the score site joins three paths and rax is not always a seat record.
void ScoreHookTests() {
    Guarded message(0x2c);
    const int32_t seat = -1;
    std::memcpy(message.data() + 0x28, &seat, 4);
    const GuestHookHandler score = debug_cooking_camp_handlers()[7];
    for (uint64_t rax : {uint64_t(0), ~uint64_t(0), uint64_t(0xcccccccccccccccc), uint64_t(7)}) {
        GuestRegs regs = Regs();
        regs.rax = rax;
        regs.rbx = message.address();
        regs.r14 = 100;
        score(&regs);
    }
    GuestRegs none = Regs();
    none.rax = ~uint64_t(0);
    score(&none);
    CHECK(none.rax == ~uint64_t(0));
}

void MessageHookTests() {
    Guarded message(0x14);
    const int32_t high_word_type = 0x7a0003;
    std::memcpy(message.data() + 0x10, &high_word_type, 4);
    CHECK(debug_cooking_camp_message_type(message.address()) == 3);
    const int32_t negative = static_cast<int32_t>(0x7affffff);
    std::memcpy(message.data() + 0x10, &negative, 4);
    CHECK(debug_cooking_camp_message_type(message.address()) == -1);
    CHECK(debug_cooking_camp_message_type(0) == -1);
    const int32_t zero = 0x7a0000;
    std::memcpy(message.data() + 0x10, &zero, 4);
    CHECK(debug_cooking_camp_message_type(message.address()) == 0);

    // Only the types the handler reads beyond +0x14 may be read beyond it: nothing but type 0 holds a sub-command.
    for (int type : {1, 2, 3, 7, 9, 10, 11, 13, 900}) {
        const int32_t word = 0x7a0000 | type;
        std::memcpy(message.data() + 0x10, &word, 4);
        GuestRegs regs = Regs();
        regs.rsi = message.address();
        debug_cooking_camp_handlers()[2](&regs);
        debug_cooking_camp_handlers()[3](&regs);
    }
    GuestRegs null_message = Regs();
    debug_cooking_camp_handlers()[2](&null_message);
    debug_cooking_camp_handlers()[3](&null_message);

    Guarded request(0x30);
    const int32_t request_type = 0x7a0000;
    std::memcpy(request.data() + 0x10, &request_type, 4);
    GuestRegs regs = Regs();
    regs.rsi = request.address();
    debug_cooking_camp_handlers()[3](&regs);
}

// The next round hook only reads what the session saw as the scene.
void ForeignSceneTests() {
    Reset();
    CHECK(Press(0) && Tick() == 1);
    GuestRegs scene = Regs();
    debug_cooking_camp_handlers()[0](&scene);
    Guarded foreign(8);
    GuestRegs next = Regs();
    next.rbx = foreign.address();
    next.rsi = 5;
    debug_cooking_camp_handlers()[8](&next);
    CHECK(next.rsi == 5 && State() == "in camp");
    next.rbx = 0;
    debug_cooking_camp_handlers()[8](&next);
    CHECK(next.rsi == 5 && State() == "in camp");
    debug_cooking_camp_inn_arrived();
}

void SessionTests() {
    g_guard.play = &g_world.play;
    CHECK(!Press(0));

    Reset();
    CHECK(State() == "ready");
    CHECK(debug_cooking_camp_key(DEBUG_COOKING_FIRST_SCANCODE, 0, 0, 0) == 0);
    CHECK(debug_cooking_camp_key(DEBUG_COOKING_FIRST_SCANCODE, 0, DEBUG_COOKING_MOD_CTRL | DEBUG_COOKING_MOD_OTHER, 0) == 0);
    CHECK(debug_cooking_camp_key(DEBUG_COOKING_FIRST_SCANCODE, 0, DEBUG_COOKING_MOD_CTRL, 1) == 0);
    CHECK(debug_cooking_camp_key(DEBUG_COOKING_FIRST_SCANCODE + 4, 0, DEBUG_COOKING_MOD_CTRL, 0) == 0);

    // A held key never presses again, and no press means no request.
    CHECK(debug_cooking_camp_key(DEBUG_COOKING_FIRST_SCANCODE + 1, 1, DEBUG_COOKING_MOD_CTRL, 0) == 1);
    CHECK(Tick() == 0 && g_guard.begins == 0);

    // Zero recruited adventurers: the game's generator fills the list until three classes besides the lead's exist.
    CHECK(Press(1));
    CHECK(Tick() == 1);
    CHECK(g_guard.order.size() == 1 && g_guard.order[0] == "begin" && g_guard.active);
    CHECK(g_world.generated == 5);
    CHECK(g_world.last_level == kLeadLevel && g_world.last_tier == 2);
    CHECK(g_world.inn_parties == 1 && g_world.requests == 1);
    CHECK(g_world.plan_at_party[0] == 0);
    int classes[3] = {};
    for (int seat = 1; seat <= 3; ++seat) {
        CHECK(g_world.plan_at_party[seat] >= 0x10 && g_world.plan_at_party[seat] <= 0x2d);
        CHECK(g_world.ai_at_party[seat] == 0);
        classes[seat - 1] = g_world.ListClass(g_world.plan_at_party[seat]);
        CHECK(classes[seat - 1] != kLeadClass);
    }
    CHECK(classes[0] != classes[1] && classes[1] != classes[2] && classes[0] != classes[2]);
    CHECK(g_world.PlanId(0) == 0 && g_world.PlanId(1) == -1 && g_world.PlanId(2) == -1 && g_world.PlanId(3) == -1);
    CHECK(g_world.last_round == "round/Camp_B.brb" && g_world.last_stage == -1 && g_world.last_entry == -1);
    CHECK(State() == "requested");
    for (int round = 0; round < 9; ++round) CHECK(g_world.Block(round) == (round == 0 || round == 5 || round == 7 ? 2 : 1));

    // No overlapping request: presses and frames while the camp loads change nothing.
    CHECK(Press(2));
    CHECK(Tick() == 0);
    CHECK(g_world.requests == 1 && g_guard.begins == 1);

    // The camp is created, finishes and the Inn comes back: the roster and the scene block are as before.
    RunCampToLeave(11);
    CHECK(Press(0));
    CHECK(g_world.requests == 1);
    debug_cooking_camp_inn_arrived();
    CHECK(State() == "ready" && g_guard.ends == 1 && !g_guard.active);
    for (int i = 0x10; i <= 0x2d; ++i) CHECK(g_world.ListClass(i) == 0xff);
    CHECK(g_world.PlanId(1) == -1);
    for (int round = 0; round < 9; ++round) CHECK(g_world.Block(round) == 0);
    debug_cooking_camp_inn_arrived();
    CHECK(g_guard.ends == 1);

    // Any camp, as often as wanted, without a restart.
    const int camps[] = {0, 1, 2, 0};
    const char* rounds[] = {"round/Camp_A.brb", "round/Camp_B.brb", "round/Camp_C.brb"};
    int sessions = 1;
    for (int camp : camps) {
        CHECK(Press(camp));
        CHECK(Tick() == 1);
        ++sessions;
        CHECK(g_world.last_round == rounds[camp]);
        CHECK(g_world.requests == sessions && g_guard.begins == sessions);
        RunCampToLeave(11 + camp);
        debug_cooking_camp_inn_arrived();
        CHECK(State() == "ready" && g_guard.ends == sessions && !g_guard.active);
        CHECK(g_world.ListClass(0x10) == 0xff);
    }

    // A camp left by the return to Hydeland ends the same way.
    CHECK(!debug_cooking_camp_town_return());
    CHECK(Press(0) && Tick() == 1);
    GuestRegs scene = Regs();
    debug_cooking_camp_handlers()[0](&scene);
    CHECK(debug_cooking_camp_town_return() && !debug_cooking_camp_town_return() && State() == "leaving");
    debug_cooking_camp_inn_arrived();
    CHECK(State() == "ready");

    // A native camp is left alone.
    GuestRegs native = Regs();
    native.rsi = 77;
    native.rbx = g_world.Scene();
    debug_cooking_camp_handlers()[8](&native);
    CHECK(native.rsi == 77);

    // The title ends the session with the guard.
    CHECK(Press(1) && Tick() == 1);
    g_guard.active = 0;
    debug_cooking_camp_title_reached();
    CHECK(State() == "ready");
}

void FailureTests() {
    // The generator fails: nothing is requested, the campaign is put back and a new press works.
    Reset();
    g_world.generate_fails = 1;
    CHECK(Press(0) && Tick() == 0);
    CHECK(g_guard.begins == 1 && g_guard.ends == 1 && !g_guard.active && g_world.requests == 0 && g_world.inn_parties == 0);
    CHECK(State() == "ready" && g_world.PlanId(1) == -1);
    g_world.generate_fails = 0;
    CHECK(Press(0) && Tick() == 1 && g_world.requests == 1);

    // The isolation comes before the first change to the roster.
    Reset();
    CHECK(Press(2) && Tick() == 1);
    CHECK(g_guard.order.front() == "begin" && g_world.generated > 0);
    debug_cooking_camp_inn_arrived();

    // The campaign cannot be set aside: the roster is not touched.
    Reset();
    g_guard.begin_result = 0;
    CHECK(Press(0) && Tick() == 0);
    CHECK(g_world.generated == 0 && g_world.requests == 0 && g_guard.ends == 0 && State() == "ready");

    // Refusals leave everything alone: an online room, a busy Inn, a seated party and no lead.
    for (int c = 0; c < 5; ++c) {
        Reset();
        DebugCookingInn frame = InnFrame();
        if (c == 0) frame.online_room = 1;
        if (c == 1) frame.busy = 1;
        if (c == 2) frame.local_seats = 1;
        if (c == 3) frame.remote_seats = 1;
        if (c == 4) {
            const int32_t none = -1;
            std::memcpy(g_world.Plan(), &none, 4);
        }
        CHECK(Press(0) && Tick(frame) == 0);
        CHECK(g_guard.begins == 0 && g_world.generated == 0 && g_world.requests == 0 && State() == "ready");
    }
    Reset();
    g_guard.active = 1;
    CHECK(Press(0) && Tick() == 0 && g_world.generated == 0);
    g_guard.active = 0;

    // The camp never loads: the session ends by itself and another press works.
    Reset();
    CHECK(Press(0) && Tick() == 1);
    int frames = 0;
    while (State() == "requested" && frames < 2000) {
        Tick();
        ++frames;
    }
    CHECK(frames == 901 && State() == "ready" && g_guard.ends == 1 && !g_guard.active);
    for (int round = 0; round < 9; ++round) CHECK(g_world.Block(round) == 0);
    CHECK(Press(1) && Tick() == 1);
    debug_cooking_camp_inn_arrived();

    // A press that waited too long for the Inn is dropped, not run later.
    Reset();
    CHECK(Press(0));
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    CHECK(Tick() == 0 && g_guard.begins == 0);
    CHECK(Tick() == 0 && g_guard.begins == 0);

    // The boss ingredient route and the switch that turns it off.
    Reset();
    SetEnv(DEBUG_COOKING_BOSS_ENV, "2");
    Arm();
    CHECK(Press(0) && Tick() == 1);
    for (int round = 0; round < 9; ++round) CHECK(g_world.Block(round) == (round >= 1 && round <= 4 ? 1 : 2));
    debug_cooking_camp_inn_arrived();
    SetEnv(DEBUG_COOKING_BOSS_ENV, "0");
    Arm();
    CHECK(Press(0) && Tick() == 1);
    for (int round = 0; round < 9; ++round) CHECK(g_world.Block(round) == 0);
    debug_cooking_camp_inn_arrived();
    // No boss ingredients, and a chosen subset of rounds; everything else stays as the game has it.
    CHECK(debug_cooking_boss_rounds(nullptr) == 0x1ffu && debug_cooking_boss_rounds("") == 0x1ffu && debug_cooking_boss_rounds("1") == 0x1ffu);
    CHECK(debug_cooking_boss_rounds("none") == 0 && debug_cooking_boss_rounds("only:0,5,7") == ((1u << 0) | (1u << 5) | (1u << 7)));
    CHECK(debug_cooking_boss_rounds("only:") == 0 && debug_cooking_boss_rounds("only:9") == 0x1ffu && debug_cooking_boss_rounds("only:x") == 0x1ffu);
    CHECK(debug_cooking_boss_route("none") == 1 && debug_cooking_boss_route("only:0,5") == 1);
    debug_cooking_camp_inn_arrived();
    Reset();
    SetEnv(DEBUG_COOKING_BOSS_ENV, "none");
    Arm();
    CHECK(Press(0) && Tick() == 1);
    for (int round = 0; round < 9; ++round) CHECK(g_world.Block(round) == 0);
    debug_cooking_camp_inn_arrived();
    Reset();
    SetEnv(DEBUG_COOKING_BOSS_ENV, "only:0,5,7");
    Arm();
    CHECK(Press(0) && Tick() == 1);
    for (int round = 0; round < 9; ++round)
        CHECK(g_world.Block(round) == (round == 0 || round == 5 || round == 7 ? debug_cooking_boss_value(round, 1) : 0));
    debug_cooking_camp_inn_arrived();
    SetEnv(DEBUG_COOKING_BOSS_ENV, "");
}

void SiteTests(const Bytes& image, const char* label) {
    CHECK(debug_cooking_camp_verify(image.data(), image.size()));
    const DebugCookingSite* sites = nullptr;
    const size_t count = debug_cooking_camp_sites(&sites);
    CHECK(count == 9);
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = i + 1; j < count; ++j)
            CHECK(sites[i].offset + sites[i].length <= sites[j].offset || sites[j].offset + sites[j].length <= sites[i].offset);
        CHECK(sites[i].offset + sites[i].length <= kVoiceCueSite || kVoiceCueSite + kVoiceCueLength <= sites[i].offset);
        CHECK(sites[i].offset + sites[i].length <= kTownReturnSite || kTownReturnSite + kTownReturnLength <= sites[i].offset);
        Bytes broken = image;
        broken[sites[i].offset] ^= 0xff;
        CHECK(!debug_cooking_camp_verify(broken.data(), broken.size()));
    }
    Bytes shorter(image.begin(), image.end() - 1);
    CHECK(!debug_cooking_camp_verify(shorter.data(), shorter.size()));
    CHECK(!debug_cooking_camp_verify(nullptr, kImageBytes));
    for (uint32_t function : {0x3ac840u, 0x89020u, 0x81810u, 0x81980u, 0x8bc50u, 0x8bd10u}) {
        Bytes broken = image;
        broken[function] ^= 0xff;
        CHECK(!debug_cooking_camp_verify(broken.data(), broken.size()));
    }

    GuestHook hooks[16] = {};
    const GuestHookHandler* handlers = debug_cooking_camp_handlers();
    for (size_t i = 0; i < count; ++i) {
        hooks[i] = {sites[i].name, sites[i].offset, sites[i].length, {}, handlers[i]};
        std::memcpy(hooks[i].original, sites[i].original, sites[i].length);
    }
    const GuestImageId id{kImageBytes, kEntry};
    size_t bad = 0;
    CHECK(guest_hooks_verify(image.data(), image.size(), kEntry, &id, hooks, count, &bad) == GUEST_HOOK_OK);
    const GuestImageId wrong{kImageBytes, kEntry + 1};
    CHECK(guest_hooks_verify(image.data(), image.size(), kEntry, &wrong, hooks, count, &bad) == GUEST_HOOK_WRONG_IMAGE);
    std::printf("DEBUG_SAULO cooking camp: %s sites verified (%zu hooks)\n", label, count);
}

constexpr size_t kStubOffset = (kImageBytes + 0xfff) & ~size_t(0xfff);
Bytes Laid(const Bytes& image) {
    Bytes whole(kStubOffset + 16 * 0x100, 0);
    std::copy(image.begin(), image.end(), whole.begin());
    return whole;
}

void InstallTests() {
    SetEnv(DEBUG_COOKING_CAMP_ENV, "");
    CHECK(debug_cooking_camp_stub_bytes("CUSA10454-1.00") == 0);
    const Bytes original = Synthetic();
    Bytes whole = Laid(original);
    const size_t stubs_size = whole.size() - kStubOffset;
    auto install = [&](Bytes& laid, uint64_t entry, const char* game, int online, size_t size) {
        return debug_cooking_camp_install(laid.data(), kImageBytes, entry, game, online, laid.data() + kStubOffset, size);
    };
    CHECK(install(whole, kEntry, "CUSA10454-1.00", 0, stubs_size) == 0);
    CHECK(std::equal(original.begin(), original.end(), whole.begin()));
    CHECK(State() == "off" && !Press(0));

    SetEnv(DEBUG_COOKING_CAMP_ENV, "A");
    CHECK(debug_cooking_camp_stub_bytes("CUSA10454-1.00") == 0);
    CHECK(install(whole, kEntry, "CUSA10454-1.00", 0, stubs_size) == 0);

    SetEnv(DEBUG_COOKING_CAMP_ENV, "1");
    CHECK(debug_cooking_camp_stub_bytes("CUSA10454-1.00") == 9 * guest_hook_stub_size());
    CHECK(debug_cooking_camp_stub_bytes("CUSA10454-1.01") == 0 && debug_cooking_camp_stub_bytes(nullptr) == 0);
    CHECK(install(whole, kEntry, "CUSA10454-1.01", 0, stubs_size) == 0);
    CHECK(install(whole, kEntry, "CUSA10454-1.00", 1, stubs_size) == 0);
    CHECK(install(whole, kEntry + 1, "CUSA10454-1.00", 0, stubs_size) == 0);
    Bytes broken = Laid(original);
    broken[0x38f380] ^= 0xff;
    CHECK(install(broken, kEntry, "CUSA10454-1.00", 0, stubs_size) == 0);
    CHECK(install(whole, kEntry, "CUSA10454-1.00", 0, guest_hook_stub_size()) == 0);
    CHECK(std::equal(original.begin(), original.end(), whole.begin()));
    CHECK(State() == "off" && !debug_cooking_camp_active());

    CHECK(install(whole, kEntry, "CUSA10454-1.00", 0, stubs_size) == 1);
    CHECK(!std::equal(original.begin(), original.end(), whole.begin()));
    CHECK(State() == "ready");
    SetEnv(DEBUG_COOKING_CAMP_ENV, "");
}

bool PressSolo() {
    return debug_cooking_camp_key(DEBUG_COOKING_SOLO_SCANCODE, 0, DEBUG_COOKING_MOD_CTRL, 0) == 1;
}

// Ctrl+F3: camp A with the lead alone, recruited companions left out, no adventurer generated, the tutorial skipped
// through the game's own flag inside the snapshot, and everything back afterwards.
void SoloSessionTests() {
    Reset();
    uint8_t* recruit = g_world.play.data() + kListAt + 5 * kRecord;
    recruit[0x27] = 1;
    recruit[0x26] = 9;
    const int32_t companion = 5;
    std::memcpy(g_world.Plan() + 4, &companion, 4);
    g_world.Plan()[0x21] = 1;
    CHECK(g_world.play[0x2d] == 0);

    CHECK(PressSolo() && Tick() == 1);
    CHECK(g_world.generated == 0 && g_world.inn_parties == 1 && g_world.requests == 1);
    CHECK(g_world.last_round == "round/Camp_A.brb");
    CHECK(g_world.plan_at_party[0] == 0);
    for (int seat = 1; seat <= 3; ++seat) CHECK(g_world.plan_at_party[seat] == -1 && g_world.ai_at_party[seat] == 0);
    CHECK(g_world.PlanId(1) == 5 && g_world.Plan()[0x21] == 1);
    CHECK(g_world.play[0x2d] == 1);
    CHECK(debug_cooking_camp_solo() == 1 && debug_cooking_camp_variant() == 0 && debug_cooking_camp_tutorial_kept() == 0);
    for (int round = 0; round < 9; ++round) CHECK(g_world.Block(round) != 0);

    RunCampToLeave(11);
    debug_cooking_camp_inn_arrived();
    CHECK(State() == "ready" && g_guard.ends == 1 && !g_guard.active);
    CHECK(g_world.play[0x2d] == 0 && g_world.PlanId(1) == 5 && g_world.ListClass(5) == 1);
    CHECK(debug_cooking_camp_solo() == 0 && debug_cooking_camp_variant() == -1);

    // Repeated, then a party camp right after: the party camp generates and seats three companions again.
    CHECK(PressSolo() && Tick() == 1 && g_world.generated == 0);
    RunCampToLeave(11);
    debug_cooking_camp_inn_arrived();
    CHECK(Press(1) && Tick() == 1);
    CHECK(debug_cooking_camp_solo() == 0 && g_world.last_round == "round/Camp_B.brb");
    for (int seat = 1; seat <= 3; ++seat) CHECK(g_world.plan_at_party[seat] >= 0x10);
    CHECK(g_world.play[0x2d] == 1);
    debug_cooking_camp_inn_arrived();
    CHECK(g_world.play[0x2d] == 0);

    // The tutorial kept on request.
    Reset();
    SetEnv(DEBUG_COOKING_TUTORIAL_ENV, "1");
    CHECK(PressSolo() && Tick() == 1);
    CHECK(g_world.play[0x2d] == 0 && debug_cooking_camp_tutorial_kept() == 1);
    debug_cooking_camp_inn_arrived();
    SetEnv(DEBUG_COOKING_TUTORIAL_ENV, "");
}

// A scratch directory under the system temp folder; only files this test made are removed.
struct ScratchDir {
    fs::path path;
    ScratchDir() {
        const fs::path temp = fs::weakly_canonical(fs::temp_directory_path());
        path = temp / ("dcp_cooking_capture_test_" + std::to_string(reinterpret_cast<uintptr_t>(this) & 0xffffff));
        fs::create_directories(path);
    }
    ~ScratchDir() {
        std::error_code ec;
        const fs::path temp = fs::weakly_canonical(fs::temp_directory_path(), ec);
        const fs::path canonical = fs::weakly_canonical(path, ec);
        if (ec || canonical.empty() || canonical.parent_path() != temp ||
            canonical.filename().string().rfind("dcp_cooking_capture_test_", 0) != 0)
            return;
        for (const auto& entry : fs::directory_iterator(canonical, ec))
            if (entry.path().extension() == ".jsonl") fs::remove(entry.path(), ec);
        fs::remove(canonical, ec);
    }
};

std::vector<std::string> Lines(const fs::path& file) {
    std::vector<std::string> lines;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    return lines;
}

long long Field(const std::string& line, const char* key) {
    const std::string needle = std::string("\"") + key + "\":";
    const size_t at = line.find(needle);
    return at == std::string::npos ? -1 : std::atoll(line.c_str() + at + needle.size());
}

CookingCaptureFrame CaptureWorld(uint32_t frame) {
    CookingCaptureFrame f = {};
    f.frame = frame;
    f.frames_left = 5999 - static_cast<int>(frame);
    f.tutorial_step = 0x13;
    f.seats[0].kind = 1;
    f.seats[0].pad_valid = 1;
    f.seats[0].held_object = f.seats[0].held_unit = -1;
    f.seats[0].hover_unit = -1;
    for (int s = 1; s < 4; ++s) f.seats[s].held_object = f.seats[s].held_unit = f.seats[s].hover_unit = -1;
    const int subtypes[3] = {0, 8, 0x10 + 9};
    for (int i = 0; i < 3; ++i) {
        CookingCaptureObject& o = f.objects[f.object_count++];
        o.address = 0x1000 * (i + 1);
        o.subtype = subtypes[i];
        o.item = i == 2 ? 125 : 0;
        o.state = i == 2 ? 0xa4 : 0xa4;
        o.linked_unit = -1;
        o.placer = i == 1 ? -1 : -1;
        o.bites = o.dishes = o.target_unit = -1;
        o.unit = 100 + i;
    }
    f.objects[0].x = -235;
    f.objects[0].y = -95;
    return f;
}

void CaptureTests() {
    char name[256];
    CHECK(cooking_capture_file_name("C:\\logs\\dragons_crown_pro_693.log", 1, name, sizeof(name)) &&
          std::string(name) == "C:\\logs\\dragons_crown_pro_693_cooking_capture.jsonl");
    CHECK(cooking_capture_file_name("/l/dragons_crown_pro_7.log", 3, name, sizeof(name)) &&
          std::string(name) == "/l/dragons_crown_pro_7_cooking_capture_3.jsonl");
    CHECK(!cooking_capture_file_name("", 1, name, sizeof(name)) && !cooking_capture_file_name(nullptr, 1, name, sizeof(name)));
    CHECK(!cooking_capture_file_name("/l/x.log", 1, name, 8));

    // Nothing happens without a capture: every entry point is a no-op.
    cooking_capture_configure(nullptr, 0, "");
    CookingCaptureStart start = {};
    start.session = 1;
    start.build = "CUSA10454-1.00";
    start.camp = "A";
    start.solo = 1;
    CHECK(!cooking_capture_begin(&start) && !cooking_capture_active());
    CookingCaptureFrame idle = CaptureWorld(1);
    cooking_capture_frame(&idle);
    cooking_capture_event("X", 0, "");
    cooking_capture_end("nothing");

    ScratchDir dir;
    const std::string log = (dir.path / "dragons_crown_pro_123.log").string();
    static Bytes image(0xb0c000, 0);
    cooking_capture_configure(image.data(), image.size(), log.c_str());
    CHECK(cooking_capture_begin(&start) && cooking_capture_active());
    const fs::path file = dir.path / "dragons_crown_pro_123_cooking_capture.jsonl";
    CHECK(std::string(cooking_capture_path()) == file.string());

    // The player moves, presses, the food under the cursor is picked up and lands in pot 0 placed by seat 0.
    for (uint32_t frame = 1; frame <= 8; ++frame) {
        CookingCaptureFrame f = CaptureWorld(frame);
        f.seats[0].screen_x = 10.0f * frame;
        f.seats[0].screen_y = 5.0f;
        if (frame >= 3) f.seats[0].hover_unit = 102;
        if (frame >= 4 && frame <= 5) f.seats[0].buttons_held = 1u << 3, f.seats[0].actions_held = 2;
        if (frame >= 5) f.objects[2].state = 0, f.seats[0].held_object = 2, f.seats[0].held_unit = 102;
        if (frame >= 7) {
            f.objects[1].linked_unit = 1100;
            f.objects[1].placer = 0;
            f.objects[2].state = 0xa4;
            f.seats[0].held_object = f.seats[0].held_unit = -1;
        }
        f.seats[0].axes[2] = frame < 4 ? 0.5f : 0.0f;
        cooking_capture_frame(&f);
    }

    // Messages: the verified classes are decoded within their sizes; anything else only by its type word.
    Guarded campcmd(0x150);
    const uint64_t campcmd_vt = reinterpret_cast<uint64_t>(image.data()) + 0xb0bee0 + 0x10;
    std::memcpy(campcmd.data(), &campcmd_vt, 8);
    const int32_t type0 = 0, seat0 = 0;
    const int16_t target = 1100;
    std::memcpy(campcmd.data() + 0x10, &type0, 4);
    campcmd.data()[0x2e] = 1;
    std::memcpy(campcmd.data() + 0x120, &seat0, 4);
    std::memcpy(campcmd.data() + 0x124, &target, 2);
    cooking_capture_message("receiver", 0x2000, campcmd.address());
    Guarded cursor(0x2e);
    const uint64_t cursor_vt = reinterpret_cast<uint64_t>(image.data()) + 0xb0bd60 + 0x10;
    std::memcpy(cursor.data(), &cursor_vt, 8);
    const int32_t type10 = 10;
    std::memcpy(cursor.data() + 0x10, &type10, 4);
    std::memcpy(cursor.data() + 0x28, &seat0, 4);
    std::memcpy(cursor.data() + 0x2c, &target, 2);
    cooking_capture_message("manager", 0x9999, cursor.address());
    Guarded unknown(0x14);
    const uint64_t other_vt = 0x1234;
    std::memcpy(unknown.data(), &other_vt, 8);
    const int32_t type3 = 3;
    std::memcpy(unknown.data() + 0x10, &type3, 4);
    cooking_capture_message("manager", 0, unknown.address());
    cooking_capture_message("manager", 0, 0);
    cooking_capture_ai_event(1, "PLAN", "\"planned_ingredient\":125");
    cooking_capture_end("test done");
    CHECK(!cooking_capture_active());

    const std::vector<std::string> lines = Lines(file);
    CHECK(lines.size() > 10);
    long long seq = -1, frame = -1, time = -1;
    auto count = [&](const char* ev) {
        int n = 0;
        for (const auto& line : lines) n += line.find(std::string("\"ev\":\"") + ev + "\"") != std::string::npos;
        return n;
    };
    for (const auto& line : lines) {
        CHECK(!line.empty() && line.front() == '{' && line.back() == '}' && line.find(",}") == std::string::npos);
        CHECK(Field(line, "seq") == seq + 1);
        CHECK(Field(line, "f") >= frame && Field(line, "t_us") >= time);
        seq = Field(line, "seq");
        frame = Field(line, "f");
        time = Field(line, "t_us");
    }
    CHECK(lines.front().find("\"ev\":\"CAPTURE_START\"") != std::string::npos && lines.front().find("\"mode\":\"solo") != std::string::npos);
    CHECK(lines.back().find("\"ev\":\"CAPTURE_END\"") != std::string::npos && Field(lines.back(), "dropped") == 0);
    CHECK(count("OBJECT_DISCOVERED") == 3 && count("BUTTON_DOWN") == 1 && count("BUTTON_UP") == 1);
    CHECK(count("ACTION_DOWN") == 1 && count("ACTION_UP") == 1 && count("STICK") >= 1);
    CHECK(count("CURSOR_MOVE") == 8 && count("HOVER_CHANGED") == 2 && count("TUTORIAL_CHANGED") == 1);
    CHECK(count("FOOD_HELD") == 1 && count("FOOD_RELEASED") == 1 && count("LINK_SET") == 1);
    int picks = 0, places = 0;
    for (const auto& line : lines) {
        if (line.find("\"ev\":\"ACTION_OBSERVED\"") == std::string::npos) continue;
        picks += line.find("\"action\":\"PICK\"") != std::string::npos &&
                 line.find("\"attribution_source\":\"held_iface\"") != std::string::npos &&
                 line.find("\"actor_kind\":\"human\"") != std::string::npos;
        places += line.find("\"action\":\"PLACE\"") != std::string::npos &&
                  line.find("\"attribution_source\":\"placer\"") != std::string::npos;
    }
    CHECK(picks == 1 && places == 1);
    int decoded = 0;
    for (const auto& line : lines) {
        decoded += line.find("\"class\":\"CAMPCMD\"") != std::string::npos && line.find("\"sub\":1") != std::string::npos &&
                   line.find("\"target_unit\":1100") != std::string::npos && line.find("\"corr\":\"c1\"") != std::string::npos;
        decoded += line.find("\"class\":\"CURSOR_ON_OFF_NOTIFY\"") != std::string::npos && line.find("\"unit\":1100") != std::string::npos;
        decoded += line.find("\"class\":\"OTHER\"") != std::string::npos && line.find("\"type\":3") != std::string::npos;
        decoded += line.find("\"ev\":\"PLAN\"") != std::string::npos && line.find("\"planned_ingredient\":125") != std::string::npos;
    }
    CHECK(decoded == 4);

    // A second session of the same run gets its own file.
    start.session = 2;
    start.solo = 0;
    CHECK(cooking_capture_begin(&start));
    cooking_capture_end("second");
    CHECK(fs::exists(dir.path / "dragons_crown_pro_123_cooking_capture_2.jsonl"));
    cooking_capture_configure(nullptr, 0, "");
}

}  // namespace

int main() {
    ParsingTests();
    HotkeyConflictTests();
    PickTests();
    SessionTests();
    FailureTests();
    ScoreHookTests();
    MessageHookTests();
    ForeignSceneTests();
    SoloSessionTests();
    CaptureTests();
    const Bytes synthetic = Synthetic();
    SiteTests(synthetic, "synthetic");
    InstallTests();
    const fs::path local = fs::path(DCP_SOURCE_DIR) / "build" / "image" / "v1.03" / "boot.bin";
    Bytes image;
    if (fs::exists(local) && ReadBootImage(local, &image)) {
        SiteTests(image, "local US 1.00");
    } else {
        std::puts("DEBUG_SAULO cooking camp: no local US 1.00 boot image; real-executable checks SKIPPED");
    }
    std::printf("DEBUG_SAULO cooking camp tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
