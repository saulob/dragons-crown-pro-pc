// AI Companion Cooking: native semantics on keyframes of the human reference capture 693, the profile assignment and
// flow tables, the executor against a camp model built from the contracts and hover regions verified in capture 693,
// and the hook sites and virtual pad against the local US 1.00 image. A pass here does not prove cooking in
// the real game.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <unistd.h>

#include "ai_cooking.h"
#include "cooking_timer.h"
#include "ai_cooking_profiles.h"
#include "ai_cooking_recipes.h"
#include "guest_hook.h"

namespace fs = std::filesystem;

namespace {

int g_checks = 0, g_failures = 0;
#define CHECK(condition)                                             \
    do {                                                             \
        ++g_checks;                                                  \
        if (!(condition)) {                                          \
            ++g_failures;                                            \
            std::printf("FAIL line %d: %s\n", __LINE__, #condition); \
        }                                                            \
    } while (0)

// stdout goes to a scratch file under the system temp folder while the companions log; only that file is removed.
struct Quiet {
    fs::path dir, file;
    int saved = -1;
    Quiet() {
        const fs::path temp = fs::weakly_canonical(fs::temp_directory_path());
        dir = temp / ("dcp_ai_cooking_test_" + std::to_string(::getpid()));
        std::error_code ec;
        fs::create_directories(dir, ec);
        file = dir / "log.txt";
        std::fflush(stdout);
        saved = ::dup(1);
        if (!std::freopen(file.string().c_str(), "w", stdout)) saved = -1;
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
        if (ec || canonical.parent_path() != temp || canonical.filename().string().rfind("dcp_ai_cooking_test_", 0) != 0) return;
        fs::remove(canonical / "log.txt", ec);
        fs::remove(canonical, ec);
    }
};

unsigned g_frame = 0;

struct Event {
    int seat;
    std::string name, fields;
    unsigned frame;
};
std::vector<Event> g_events;
void Sink(int seat, const char* event, const char* fields) { g_events.push_back({seat, event, fields ? fields : "", g_frame}); }
int Count(const char* name, int seat = -2) {
    int n = 0;
    for (const Event& e : g_events) n += e.name == name && (seat == -2 || e.seat == seat);
    return n;
}

// frame, unit, subtype, item, state, linked, target, level, placer, bites, x, y, held by seat 0. Unit -1 rows are seat 0:
// its hovered unit (linked column) and cursor point. Replayed from a recorded human camp.
struct Row {
    int frame, unit, subtype, item, state, linked, target, level, placer, bites;
    float x, y;
    int held;
};
const Row k693[] = {
    // 335: ingredient 144 (item 127) picked up
    {335, 123, 0, 0, 164, -1, -1, -1, -1, -1, -235.0f, -95.0f, 0},
    {335, 127, 4, 0, 164, -1, -1, -1, -1, -1, 0.0f, 0.0f, 0},
    {335, 131, 8, 0, 164, -1, -1, -1, -1, -1, 0.0f, 0.0f, 0},
    {335, 132, 9, 0, 164, -1, -1, -1, -1, -1, 0.0f, 0.0f, 0},
    {335, 135, 12, 0, 164, -1, -1, -1, -1, 0, 0.0f, 0.0f, 0},
    {335, 144, 28, 127, 0, -1, -1, -1, -1, -1, -376.0f, 166.0f, 1},
    {335, -1, -1, 0, 0, 144, 0, 0, 0, 0, -478.9f, 128.9f, 0},
    // 460: released toward cookware 131 at 459, cookware links it with placer 0
    {460, 123, 0, 0, 164, -1, -1, -1, -1, -1, -235.0f, -95.0f, 0},
    {460, 127, 4, 0, 164, -1, -1, -1, -1, -1, 0.0f, 0.0f, 0},
    {460, 131, 8, 0, 2, 144, -1, 0, 0, -1, 0.0f, 0.0f, 0},
    {460, 132, 9, 0, 164, -1, -1, -1, -1, -1, 0.0f, 0.0f, 0},
    {460, 135, 12, 0, 164, -1, -1, -1, -1, 0, 0.0f, 0.0f, 0},
    {460, 144, 28, 127, 2, -1, 131, -1, -1, -1, -376.0f, 166.0f, 0},
    {460, -1, -1, 0, 0, 131, 0, 0, 0, 0, -338.0f, -212.1f, 0},
    // 1356: the station press stirs cookware 131 (state 4) at level 2
    {1356, 123, 0, 0, 14, -1, -1, -1, -1, -1, -235.0f, -95.0f, 0},
    {1356, 127, 4, 0, 164, -1, -1, -1, -1, -1, 0.0f, 0.0f, 0},
    {1356, 131, 8, 0, 4, 144, -1, 2, 0, -1, 0.0f, 0.0f, 0},
    {1356, 132, 9, 0, 3, 138, -1, 2, 0, -1, 0.0f, 0.0f, 0},
    {1356, 135, 12, 0, 164, -1, -1, -1, -1, 0, 0.0f, 0.0f, 0},
    {1356, 144, 28, 127, 3, -1, 131, -1, -1, -1, -376.0f, 166.0f, 0},
    {1356, -1, -1, 0, 0, 123, 0, 0, 0, 0, -368.5f, -141.9f, 0},
    // 1924: the station press at level 4 lifts the dish: carrier 127 links 144 and is held
    {1924, 123, 0, 0, 14, -1, -1, -1, -1, -1, -235.0f, -95.0f, 0},
    {1924, 127, 4, 0, 5, 144, -1, -1, -1, -1, -199.9f, -465.8f, 1},
    {1924, 131, 8, 0, 5, 144, -1, 4, 0, -1, 0.0f, 0.0f, 0},
    {1924, 132, 9, 0, 3, 138, -1, 3, 0, -1, 0.0f, 0.0f, 0},
    {1924, 135, 12, 0, 164, -1, -1, -1, -1, 0, 0.0f, 0.0f, 0},
    {1924, 144, 28, 127, 3, -1, 131, -1, -1, -1, -376.0f, 166.0f, 0},
    {1924, -1, -1, 0, 0, 123, 0, 0, 0, 0, -231.9f, -193.8f, 0},
    // 2363: served: the plate holds 144 while the cookware still links it
    {2363, 123, 0, 0, 164, -1, -1, -1, -1, -1, -235.0f, -95.0f, 0},
    {2363, 127, 4, 0, 6, 144, -1, -1, -1, -1, -248.9f, 198.2f, 0},
    {2363, 131, 8, 0, 6, 144, -1, 4, 0, -1, 0.0f, 0.0f, 0},
    {2363, 132, 9, 0, 3, 138, -1, 4, 0, -1, 0.0f, 0.0f, 0},
    {2363, 135, 12, 0, 5, 144, -1, -1, -1, 3, 0.0f, 0.0f, 0},
    {2363, 144, 28, 127, 3, -1, 131, 4, -1, -1, -342.0f, 246.0f, 0},
    {2363, -1, -1, 0, 0, 135, 0, 0, 0, 0, -320.7f, 255.7f, 0},
    // 2470: the cookware dropped its link a frame after the carrier, its level and state are still those of the dish
    {2470, 123, 0, 0, 164, -1, -1, -1, -1, -1, -235.0f, -95.0f, 0},
    {2470, 127, 4, 0, 164, -1, -1, -1, -1, -1, -248.9f, 198.2f, 0},
    {2470, 131, 8, 0, 6, -1, -1, 4, 0, -1, 0.0f, 0.0f, 0},
    {2470, 132, 9, 0, 3, 138, -1, 4, 0, -1, 0.0f, 0.0f, 0},
    {2470, 135, 12, 0, 7, 144, -1, -1, -1, 3, 0.0f, 0.0f, 0},
    {2470, -1, -1, 0, 0, 137, 0, 0, 0, 0, -139.6f, 114.9f, 0},
    // 2496: available again
    {2496, 123, 0, 0, 164, -1, -1, -1, -1, -1, -235.0f, -95.0f, 0},
    {2496, 127, 4, 0, 164, -1, -1, -1, -1, -1, -248.9f, 198.2f, 0},
    {2496, 131, 8, 0, 164, -1, -1, -1, 0, -1, 0.0f, 0.0f, 0},
    {2496, 132, 9, 0, 3, 138, -1, 4, 0, -1, 0.0f, 0.0f, 0},
    {2496, 135, 12, 0, 7, 144, -1, -1, -1, 3, 0.0f, 0.0f, 0},
    {2496, -1, -1, 0, 0, 149, 0, 0, 0, 0, -65.3f, 162.7f, 0},
    // 5207: seasoning 146 (item 114) released toward cookware 132, which holds food 137 at level 0
    {5207, 132, 9, 0, 2, 137, -1, 0, 0, -1, 0.0f, 0.0f, 0},
    {5207, 146, 30, 114, 2, -1, 132, -1, -1, -1, -109.9f, -134.5f, 0},
    {5207, -1, -1, 0, 0, 132, 0, 0, 0, 0, -80.9f, -191.8f, 0},
    // 5288: the game removed the seasoning object (accepted, +50 score)
    {5288, 132, 9, 0, 3, 137, -1, 1, 0, -1, 0.0f, 0.0f, 0},
    {5288, -1, -1, 0, 0, 143, 0, 0, 0, 0, 513.8f, 190.1f, 0},
};

AiCookWorld WorldAt(int frame) {
    AiCookWorld w = {};
    w.frame = uint32_t(frame);
    w.frames_left = 5999 - frame;
    w.playing = 1;
    w.seats[0].kind = AI_COOK_SEAT_HUMAN;
    w.seats[0].has_cursor = 1;
    w.seats[0].hover_unit = -1;
    for (int s = 1; s < 4; ++s) w.seats[s].hover_unit = -1;
    for (const Row& r : k693) {
        if (r.frame != frame) continue;
        if (r.unit < 0) {
            w.seats[0].hover_unit = r.linked;
            w.seats[0].x = r.x;
            w.seats[0].y = r.y;
            continue;
        }
        AiCookObject& o = w.objects[w.object_count++];
        o.address = 0x100000u + uint64_t(r.unit) * 0x10000u;
        o.unit = r.unit;
        o.subtype = r.subtype;
        o.group = r.subtype < 4 ? AI_COOK_STATION : r.subtype < 8 ? AI_COOK_CARRIER : r.subtype < 12 ? AI_COOK_COOKWARE
                  : r.subtype < 16 ? AI_COOK_PLATE : AI_COOK_FOOD;
        o.index = r.subtype < 16 ? r.subtype % 4 : r.subtype - 16;
        o.item = r.item;
        o.state = r.state;
        o.x = r.x;
        o.y = r.y;
        o.touch_x = r.x;
        o.touch_y = r.y;
        o.positioned = r.x != 0.0f || r.y != 0.0f;
        o.linked = o.group == AI_COOK_FOOD ? -1 : r.linked;
        o.target = r.target;
        o.level = r.level;
        o.placer = r.placer;
        o.bites = r.bites;
        if (r.held) w.seats[0].held = o.address;
    }
    return w;
}

// The semantics the executor and the capture rely on, on the human's real sequence.
void CaptureSemanticsTest() {
    int unit = -1;
    AiCookWorld w = WorldAt(335);
    CHECK(ai_cooking_seat_carry(&w, 0, &unit) == AI_COOK_CARRY_FOOD && unit == 144);
    CHECK(ai_cooking_pot_state(&w, 0) == AI_COOK_POT_AVAILABLE);

    w = WorldAt(460);
    CHECK(ai_cooking_seat_carry(&w, 0, &unit) == AI_COOK_CARRY_NONE);
    CHECK(ai_cooking_pot_state(&w, 0) == AI_COOK_POT_IN_USE && ai_cooking_pot_state(&w, 1) == AI_COOK_POT_AVAILABLE);
    const AiCookObject* food = ai_cooking_object_by_unit(&w, 144);
    const AiCookObject* pot = ai_cooking_object_of(&w, AI_COOK_COOKWARE, 0);
    CHECK(food && pot && food->target == pot->unit && pot->placer == 0 && pot->linked == 144);

    w = WorldAt(1356);
    CHECK(ai_cooking_object_of(&w, AI_COOK_COOKWARE, 0)->state == AI_COOK_POT_STIRRING);
    CHECK(ai_cooking_object_of(&w, AI_COOK_STATION, 0)->state == AI_COOK_STATION_PRESSED);
    CHECK(ai_cooking_pot_state(&w, 0) == AI_COOK_POT_IN_USE);

    w = WorldAt(1924);
    CHECK(ai_cooking_seat_carry(&w, 0, &unit) == AI_COOK_CARRY_DISH && unit == 144);
    CHECK(ai_cooking_pot_state(&w, 0) == AI_COOK_POT_DISH_OUT);

    // Served before the cookware cleanup: the dish is on the plate, the cookware is still busy, nobody carries.
    w = WorldAt(2363);
    CHECK(ai_cooking_seat_carry(&w, 0, &unit) == AI_COOK_CARRY_NONE);
    CHECK(ai_cooking_object_of(&w, AI_COOK_PLATE, 0)->linked == 144 && ai_cooking_object_of(&w, AI_COOK_PLATE, 0)->bites == 3);
    CHECK(ai_cooking_pot_state(&w, 0) == AI_COOK_POT_CLEANUP_PENDING);
    w = WorldAt(2470);
    CHECK(ai_cooking_object_of(&w, AI_COOK_COOKWARE, 0)->linked < 0);
    CHECK(ai_cooking_pot_state(&w, 0) == AI_COOK_POT_CLEANUP_PENDING);
    w = WorldAt(2496);
    CHECK(ai_cooking_pot_state(&w, 0) == AI_COOK_POT_AVAILABLE);
    CHECK(ai_cooking_pot_state(&w, 1) == AI_COOK_POT_READY);

    // A released seasoning is only on its way; acceptance is the object's removal.
    w = WorldAt(5207);
    const AiCookObject* seasoning = ai_cooking_object_by_unit(&w, 146);
    CHECK(seasoning && ai_cooking_is_seasoning(seasoning->item) && seasoning->state == AI_COOK_FOOD_RELEASED &&
          seasoning->target == ai_cooking_object_of(&w, AI_COOK_COOKWARE, 1)->unit);
    w = WorldAt(5288);
    CHECK(ai_cooking_object_by_unit(&w, 146) == nullptr);
}

// Verified hover points: the human's stable hovers become aim points; cookware never resolves to its (0, 0) origin.
void HoverLearningTest() {
    ai_cooking_forget_hover();
    for (int repeat = 0; repeat < 4; ++repeat) {
        AiCookWorld w = WorldAt(460);
        w.seats[0].hover_unit = 131;
        w.seats[0].x = -338.0f;
        w.seats[0].y = -212.0f;
        ai_cooking_learn_hover(&w);
    }
    float x = 0, y = 0;
    CHECK(!ai_cooking_learned_point(131, AI_COOK_CARRY_FOOD, &x, &y));
    CHECK(ai_cooking_learned_point(131, AI_COOK_CARRY_NONE, &x, &y) && x == -338.0f && y == -212.0f);
    for (int repeat = 0; repeat < 4; ++repeat) {
        AiCookWorld w = WorldAt(335);
        w.seats[0].hover_unit = 131;
        w.seats[0].x = -441.0f;
        w.seats[0].y = -23.0f;
        ai_cooking_learn_hover(&w);
    }
    CHECK(ai_cooking_learned_point(131, AI_COOK_CARRY_FOOD, &x, &y) && x == -441.0f && y == -23.0f);
    // A hover seen for a single frame is not kept.
    AiCookWorld flicker = WorldAt(460);
    flicker.seats[0].hover_unit = 132;
    ai_cooking_learn_hover(&flicker);
    flicker.seats[0].hover_unit = -1;
    ai_cooking_learn_hover(&flicker);
    CHECK(!ai_cooking_learned_point(132, AI_COOK_CARRY_NONE, &x, &y));
    ai_cooking_forget_hover();
}

void AssignmentTest() {
    int8_t out[4];
    CHECK(ai_cook_assign(1, 0u, nullptr, out) == 0 && out[0] == -1 && out[3] == -1);
    for (unsigned mask = 1; mask < 16; ++mask) {
        for (uint32_t seed = 1; seed < 300; ++seed) {
            CHECK(ai_cook_assign(seed, mask, nullptr, out) == __builtin_popcount(mask));
            std::set<int> used;
            int gourmet = 0;
            for (int seat = 0; seat < 4; ++seat) {
                if (mask >> seat & 1u) {
                    CHECK(out[seat] >= 0 && out[seat] < AI_COOK_PROFILE_COUNT);
                    used.insert(out[seat]);
                    gourmet += out[seat] == AI_COOK_GOURMET_PROFILE;
                } else {
                    CHECK(out[seat] == -1);
                }
            }
            CHECK(int(used.size()) == __builtin_popcount(mask));
            CHECK(gourmet == 1);
        }
    }
    int8_t again[4];
    ai_cook_assign(0x1234, 0xe, nullptr, out);
    ai_cook_assign(0x1234, 0xe, nullptr, again);
    CHECK(std::memcmp(out, again, sizeof(out)) == 0);
    // Three companions: 3 seats for the Gourmet Cook x 5 x 4 ordered profiles for the others = 60 assignments.
    std::set<int> orders, gourmet_seats;
    for (uint32_t seed = 1; seed < 20000; ++seed) {
        ai_cook_assign(seed, 0xe, nullptr, out);
        orders.insert(out[1] * 100 + out[2] * 10 + out[3]);
        for (int seat = 1; seat < 4; ++seat)
            if (out[seat] == AI_COOK_GOURMET_PROFILE) gourmet_seats.insert(seat);
    }
    CHECK(orders.size() == 60 && gourmet_seats.size() == 3);
    // One companion is always the Gourmet Cook; two companions never share a profile; non-contiguous seats work.
    for (uint32_t seed = 1; seed < 100; ++seed) {
        ai_cook_assign(seed, 0x4, nullptr, out);
        CHECK(out[2] == AI_COOK_GOURMET_PROFILE);
        ai_cook_assign(seed, 0x9, nullptr, out);
        CHECK(out[0] != out[3] && (out[0] == AI_COOK_GOURMET_PROFILE || out[3] == AI_COOK_GOURMET_PROFILE));
    }
    // The next camp moves the Gourmet Cook to another companion and avoids repeating a profile on a seat.
    const int8_t previous[4] = {-1, AI_COOK_GOURMET_PROFILE, 4, 5};
    for (uint32_t seed = 1; seed < 300; ++seed) {
        ai_cook_assign(seed, 0xe, previous, out);
        CHECK(out[1] != AI_COOK_GOURMET_PROFILE && (out[2] == AI_COOK_GOURMET_PROFILE || out[3] == AI_COOK_GOURMET_PROFILE));
        CHECK(out[2] != 4 && out[3] != 5);
        CHECK(out[1] != out[2] && out[2] != out[3] && out[1] != out[3]);
    }
    CHECK(ai_cook_stream(7, 1) != ai_cook_stream(7, 2) && ai_cook_stream(7, 1) == ai_cook_stream(7, 1));
}

bool HasStep(const AiCookProfile* p, AiCookOp op, int slot = -1, int flags = 0) {
    for (int i = 0; i < p->step_count; ++i)
        if (p->steps[i].op == op && (slot < 0 || p->steps[i].slot == slot) && (p->steps[i].flags & flags) == flags) return true;
    return false;
}

int IndexOf(const AiCookProfile* p, AiCookOp op) {
    for (int i = 0; i < p->step_count; ++i)
        if (p->steps[i].op == op) return i;
    return -1;
}

void FlowTablesTest() {
    std::set<std::string> sequences;
    for (int id = 0; id < AI_COOK_PROFILE_COUNT; ++id) {
        const AiCookProfile* p = ai_cook_profile(id);
        CHECK(p && p->id == id + 1 && p->step_count > 8 && p->step_count <= AI_COOK_FLOW_MAX);
        CHECK(p->steps[p->step_count - 1].op == AI_COOK_OP_REPEAT);
        CHECK(p->hold_min >= 5 && p->hold_max <= 8 && p->hold_min <= p->hold_max);
        for (AiCookOp op : {AI_COOK_OP_PICK_INGREDIENT, AI_COOK_OP_PLACE_INGREDIENT, AI_COOK_OP_REMOVE_DISH, AI_COOK_OP_SERVE_DISH,
                            AI_COOK_OP_SELECT_RECIPIENT, AI_COOK_OP_APPLY_SEASONING})
            CHECK(HasStep(p, op));
        CHECK(IndexOf(p, AI_COOK_OP_PICK_INGREDIENT) < IndexOf(p, AI_COOK_OP_PLACE_INGREDIENT));
        CHECK(IndexOf(p, AI_COOK_OP_PLACE_INGREDIENT) < IndexOf(p, AI_COOK_OP_REMOVE_DISH));
        CHECK(IndexOf(p, AI_COOK_OP_REMOVE_DISH) < IndexOf(p, AI_COOK_OP_SERVE_DISH));
        std::string seq;
        for (int i = 0; i < p->step_count; ++i) seq += std::to_string(p->steps[i].op) + ":" + std::to_string(p->steps[i].slot) + ",";
        sequences.insert(seq + std::to_string(p->food) + std::to_string(p->serve));
    }
    CHECK(sequences.size() == AI_COOK_PROFILE_COUNT);
    const AiCookProfile* multitasking = ai_cook_profile(2);
    CHECK(HasStep(multitasking, AI_COOK_OP_PLACE_INGREDIENT, AI_COOK_SLOT_SECOND));
    CHECK(HasStep(multitasking, AI_COOK_OP_RESERVE_COOKWARE, AI_COOK_SLOT_SECOND, AI_COOK_STEP_IF_SAFE));
    CHECK(HasStep(multitasking, AI_COOK_OP_REMOVE_DISH, AI_COOK_SLOT_CLOSEST));
    CHECK(HasStep(ai_cook_profile(3), AI_COOK_OP_APPLY_SEASONING));
    CHECK(ai_cook_profile(3)->food == AI_COOK_FOOD_SPECIAL);
    CHECK(ai_cook_profile(4)->steps[0].op == AI_COOK_OP_SELECT_RECIPIENT && ai_cook_profile(4)->serve == AI_COOK_SERVE_LEAST_FED);
    CHECK(ai_cook_profile(1)->serve == AI_COOK_SERVE_HUMAN_FIRST);
    CHECK(ai_cook_profile(5)->food == AI_COOK_FOOD_FAST && ai_cook_profile(5)->reaction_max < ai_cook_profile(0)->reaction_min);
}

// Stable native hover samples from capture 693 (unit, carry: 0 none, 1 food, 2 dish, x, y).
struct HoverSample {
    int unit, carry;
    float x, y;
};
const HoverSample k693Hover[] = {
    {123, 0, -234, -132}, {123, 0, -269, -140}, {123, 0, -302, -142}, {123, 0, -339, -142}, {123, 0, -368, -142},
    {123, 0, -265, -68},  {123, 0, -265, -95},  {123, 0, -269, -168}, {123, 0, -269, -194}, {123, 0, -242, -195},
    {123, 0, -296, -52},  {123, 0, -310, -17},  {124, 0, -163, -115}, {124, 0, -116, -142}, {124, 0, -78, -34},
    {124, 0, -115, -34},  {124, 0, -152, -34},  {124, 0, -190, -36},  {124, 0, -226, -43},  {124, 0, 15, -142},
    {124, 0, 10, -170},   {124, 0, -1, -202},   {124, 0, -78, -173},  {124, 0, -51, -172},  {125, 0, 207, -25},
    {125, 0, 139, 4},     {125, 0, 65, 15},     {125, 0, 276, -139},  {125, 0, 215, -111},  {125, 0, 148, -81},
    {125, 0, 80, -50},    {125, 0, 31, -34},    {125, 0, -21, -192},  {125, 0, -38, -141},  {125, 0, 85, -86},
    {125, 0, 145, -112},  {126, 0, 312, -142},  {126, 0, 350, -96},   {126, 0, 382, -115},  {126, 0, 390, -139},
    {126, 0, 401, -163},  {131, 1, -428, -77},  {131, 1, -419, -113}, {131, 1, -409, -149}, {131, 1, -399, -185},
    {131, 1, -388, -221}, {131, 1, -377, -255}, {131, 1, -366, -282}, {131, 1, -364, -233}, {131, 1, -338, -212},
    {131, 1, -309, -143}, {131, 1, -333, -172}, {132, 1, -206, 4},    {132, 1, -173, -14},  {132, 1, -142, -35},
    {132, 1, -123, -57},  {132, 1, -117, -82},  {132, 1, -102, -103}, {132, 1, 9, 16},      {132, 1, 36, -10},
    {132, 1, 62, -36},    {132, 1, 73, 117},    {132, 1, 95, 102},    {132, 1, -120, 10},   {133, 1, 88, -65},
    {133, 1, 139, -93},   {133, 1, 184, 31},    {133, 1, 245, -13},   {133, 1, 128, -19},   {133, 1, 53, -73},
    {133, 1, 4, -129},    {133, 1, 55, 2},      {133, 1, -19, -3},    {133, 1, 321, 21},    {133, 1, 314, -53},
    {133, 1, 294, -125},  {134, 1, 281, -39},   {134, 1, 307, -45},   {134, 1, 331, -58},   {134, 1, 351, -85},
    {134, 1, 280, -184},  {134, 1, 290, 4},     {134, 1, 250, -36},   {134, 1, 226, -64},   {134, 1, 203, -93},
    {134, 1, 338, -24},   {135, 0, -326, 250},  {135, 0, -341, 276},  {135, 0, -373, 289},  {135, 0, -365, 263},
    {135, 0, -358, 223},  {135, 0, -354, 188},  {135, 0, -350, 151},  {135, 0, -300, 252},  {135, 0, -278, 228},
    {135, 0, -262, 204},  {135, 0, -388, 226},  {135, 0, -413, 254},  {135, 2, -438, 147},  {135, 2, -285, 311},
};

// The station controls as the game builds them (0x37f560: station position + (-50,-50) stir, (+50,-50) remove, +-40),
// projected into cursor space with an affine fit of the camp transform to the 693 clicks (x' = 1.2x + 25, y' = 1.2y + 16).
void StationControls(float station_x, float out[2][4]) {
    for (int c = 0; c < 2; ++c) {
        const float cx = station_x + (c ? 50.0f : -50.0f), cy = -95.0f - 50.0f;
        out[c][0] = 1.2f * (cx - 40.0f) + 25.0f;
        out[c][1] = 1.2f * (cy - 40.0f) + 16.0f;
        out[c][2] = 1.2f * (cx + 40.0f) + 25.0f;
        out[c][3] = 1.2f * (cy + 40.0f) + 16.0f;
    }
}

bool InControl(const float r[4], float x, float y, float tolerance = 0.0f) {
    return x >= r[0] - tolerance && x <= r[2] + tolerance && y >= r[1] - tolerance && y <= r[3] + tolerance;
}

// The test's plates for seats 1-3 lie on the verified plate's row (an assumption of this model only).
constexpr float kPlateShift = 228.0f;
constexpr int kLevelFrames = 300;
constexpr int kStirReadyFrames = 110;

struct Model {
    AiCookWorld w = {};
    int timers[AI_COOK_MAX_OBJECTS] = {};
    float speed[4] = {};
    int run[4] = {};
    AiCookInput history[4][2] = {};
    int stir_wasted = 0, sub14_stir = 0, sub4 = 0, sub14_remove = 0, sub5 = 0, sub6 = 0;
    int prev_button[4] = {};
    int next_unit = 200;
    int frozen = 0;          // the game answers no click
    int presses_while_pending = 0, holds_min = 99, holds_max = 0, hold_run[4] = {}, pending[4] = {};
    int stale_stick_frames = 0, station_presses = 0, reversals = 0;
    float last_dx[4] = {}, last_dy[4] = {};
    float last_px[4] = {}, last_py[4] = {};
    int hover_lies = 0; // frames during which a carried-food hover over cookware 0 reports cookware 1
    int stations_decline = 0; // station handlers accept the click but nothing happens
    int lift_level = 3;       // the lowest cookware level the game lifts a dish at
    int decline_lifts = 0;    // the next lift clicks are accepted by the handler but the game lifts nothing
    bool plate_hover_states = false; // an empty plate shows 0 under a cursor and 1 afterwards, as in capture 697
    int unreachable_unit = -1;       // an ingredient the native hover never reports
    std::map<int, std::pair<float, float>> food_home;
    std::vector<int> picked_items;

    uint64_t next_address = 0x200000u;

    AiCookObject& Add(int unit, int subtype, int item, float x, float y) {
        AiCookObject& o = w.objects[w.object_count++];
        o = {};
        o.address = next_address += 0x10000u;
        o.unit = unit;
        o.subtype = subtype;
        o.group = subtype < 4 ? AI_COOK_STATION : subtype < 8 ? AI_COOK_CARRIER : subtype < 12 ? AI_COOK_COOKWARE
                  : subtype < 16 ? AI_COOK_PLATE : AI_COOK_FOOD;
        o.index = subtype < 16 ? subtype % 4 : subtype - 16;
        o.item = item;
        o.state = AI_COOK_IDLE;
        o.x = o.touch_x = x;
        o.y = o.touch_y = y;
        o.positioned = x != 0.0f || y != 0.0f;
        o.linked = o.target = o.level = o.placer = o.bites = -1;
        if (o.group == AI_COOK_PLATE) o.bites = 0;
        return o;
    }

    Model(int companions, int frames_left = 5999) {
        w.frames_left = frames_left;
        w.playing = 1;
        static const float stations[4] = {-235, -65, 105, 275};
        for (int k = 0; k < 4; ++k) {
            AiCookObject& station = Add(123 + k, k, 0, stations[k], -95);
            StationControls(stations[k], station.control);
            station.controls_valid = 1;
        }
        for (int k = 0; k < 4; ++k) Add(127 + k, 4 + k, 0, 0, 0);
        for (int k = 0; k < 4; ++k) Add(131 + k, 8 + k, 0, 0, 0);
        for (int k = 0; k < 4; ++k) Add(135 + k, 12 + k, 0, 0, 0);
        const struct {
            int item;
            float x, y;
        } table[] = {{123, -394, 61}, {126, 14, 105}, {124, -266, 14}, {125, -49, 112}, {129, 52, 113}, {119, 229, 108},
                     {127, -376, 166}, {113, 433, 190}, {114, 207, 163}, {115, 345, 167}};
        int unit = 140;
        for (const auto& t : table) {
            Add(unit, 16 + (unit - 140), t.item, t.x, t.y);
            food_home[t.item] = {t.x, t.y};
            ++unit;
        }
        for (int s = 0; s < 4; ++s) {
            AiCookSeat& seat = w.seats[s];
            seat.kind = s == 0 ? AI_COOK_SEAT_HUMAN : s <= companions ? AI_COOK_SEAT_AI : AI_COOK_SEAT_EMPTY;
            seat.has_cursor = seat.kind != AI_COOK_SEAT_EMPTY;
            seat.active = 255;
            seat.klass = s;
            seat.participant = 0x9000u + uint64_t(s);
            seat.x = s == 0 ? 0.0f : -200.0f + 150.0f * float(s);
            seat.y = s == 0 ? 330.0f : 40.0f;
            seat.hover_unit = -1;
        }
    }

    AiCookObject* Unit(int unit) {
        for (int i = 0; i < w.object_count; ++i)
            if (w.objects[i].unit == unit) return &w.objects[i];
        return nullptr;
    }
    AiCookObject* Of(AiCookGroup g, int index) {
        for (int i = 0; i < w.object_count; ++i)
            if (w.objects[i].group == g && w.objects[i].index == index) return &w.objects[i];
        return nullptr;
    }
    int& Timer(const AiCookObject* o) { return timers[o - w.objects]; }

    void Remove(AiCookObject* o) {
        const int i = int(o - w.objects);
        for (int j = i; j + 1 < w.object_count; ++j) {
            w.objects[j] = w.objects[j + 1];
            timers[j] = timers[j + 1];
        }
        --w.object_count;
    }

    void Respawn(int item, int subtype) {
        const auto home = food_home[item];
        AiCookObject& o = Add(next_unit++, subtype, item, home.first, home.second);
        o.state = AI_COOK_FOOD_SPAWNING;
        Timer(&o) = 30;
    }

    int Hover(int seat) {
        const AiCookSeat& s = w.seats[seat];
        const AiCookCarry carry = ai_cooking_seat_carry(&w, seat, nullptr);
        int best = -1;
        float best_d = 48.0f;
        auto consider = [&](int unit, float x, float y) {
            const float d = std::hypot(s.x - x, s.y - y);
            if (d < best_d) best_d = d, best = unit;
        };
        for (const HoverSample& h : k693Hover) {
            const int plate_seat = h.unit == 135 ? 0 : -1;
            if (h.unit >= 131 && h.unit <= 134) {
                if (carry == AI_COOK_CARRY_FOOD || carry == AI_COOK_CARRY_SEASONING) consider(h.unit, h.x, h.y);
            } else if (h.unit >= 123 && h.unit <= 126) {
                const AiCookObject* pot = Of(AI_COOK_COOKWARE, h.unit - 123);
                if (carry == AI_COOK_CARRY_NONE && pot->linked >= 0) consider(h.unit, h.x, h.y);
            } else if (plate_seat == 0) {
                for (int p = 0; p < 4; ++p)
                    if (w.seats[p].kind != AI_COOK_SEAT_EMPTY && (carry == AI_COOK_CARRY_DISH || carry == AI_COOK_CARRY_NONE))
                        consider(135 + p, h.x + kPlateShift * float(p), h.y);
            }
        }
        for (int k = 0; carry == AI_COOK_CARRY_NONE && k < 4; ++k) {
            const AiCookObject* station = Of(AI_COOK_STATION, k);
            if (Of(AI_COOK_COOKWARE, k)->linked < 0) continue;
            for (int c = 0; c < 2; ++c)
                if (InControl(station->control[c], s.x, s.y)) best = station->unit, best_d = 0.0f;
        }
        if (carry == AI_COOK_CARRY_NONE)
            for (int i = 0; i < w.object_count; ++i) {
                const AiCookObject& o = w.objects[i];
                if (o.group == AI_COOK_FOOD && o.unit != unreachable_unit && (o.state == AI_COOK_IDLE || o.state == AI_COOK_FOOD_HOVERED))
                    consider(o.unit, o.touch_x, o.touch_y);
            }
        if (hover_lies > 0 && best == 131 && seat != 0) {
            best = 132;
            --hover_lies;
        }
        return best;
    }

    void Click(int seat, int hover) {
        AiCookSeat& s = w.seats[seat];
        int carried = -1;
        const AiCookCarry carry = ai_cooking_seat_carry(&w, seat, &carried);
        AiCookObject* h = Unit(hover);
        if (carry == AI_COOK_CARRY_NONE && h && h->group == AI_COOK_FOOD && h->state == AI_COOK_IDLE) {
            h->state = AI_COOK_FOOD_HELD;
            s.held = h->address;
            picked_items.push_back(h->item);
        } else if ((carry == AI_COOK_CARRY_FOOD || carry == AI_COOK_CARRY_SEASONING) && h && h->group == AI_COOK_COOKWARE) {
            AiCookObject* food = Unit(carried);
            if (carry == AI_COOK_CARRY_FOOD && h->linked < 0 && h->level < 0 && h->state != AI_COOK_POT_SERVED) {
                food->state = AI_COOK_FOOD_RELEASED;
                food->target = h->unit;
                h->linked = food->unit;
                h->level = 0;
                h->placer = seat;
                h->state = AI_COOK_POT_PLACED;
                Timer(h) = 0;
                s.held = 0;
                Respawn(food->item, food->subtype);
            } else if (carry == AI_COOK_CARRY_SEASONING && h->linked >= 0) {
                food->state = AI_COOK_FOOD_RELEASED;
                food->target = h->unit;
                Timer(food) = 80;
                s.held = 0;
            }
        } else if ((carry == AI_COOK_CARRY_FOOD || carry == AI_COOK_CARRY_SEASONING) && !(h && h->group == AI_COOK_COOKWARE)) {
            // Letting go away from any cookware puts the object down where it was (capture 697: a dropped seasoning).
            Unit(carried)->state = AI_COOK_IDLE;
            s.held = 0;
        } else if (h && h->group == AI_COOK_STATION) {
            // The station handler's own order: level above 0, nothing carried, stir control below level 3, remove control.
            AiCookObject* pot = Of(AI_COOK_COOKWARE, h->index);
            const char* branch = pot->level <= 0                                                      ? "cookware level is 0 or empty"
                                 : carry != AI_COOK_CARRY_NONE                                        ? "the cursor carries an object"
                                 : pot->level < 3 && InControl(h->control[0], s.x, s.y)               ? "STIR"
                                 : InControl(h->control[1], s.x, s.y)                                 ? "REMOVE"
                                                                                                      : "point outside the stir and remove controls";
            const bool accepted = !std::strcmp(branch, "STIR") || !std::strcmp(branch, "REMOVE");
            ai_cooking_native_click(seat, AI_COOK_STATION, h->index, branch, accepted, s.x, s.y);
            if (!accepted) return;
            const bool stir = !std::strcmp(branch, "STIR");
            ++(stir ? sub14_stir : sub14_remove);
            if (stir && pot->state != AI_COOK_POT_HIGHLIGHTED) {
                ++stir_wasted;
                if (std::getenv("DCP_AI_COOKING_TEST_VERBOSE")) std::fprintf(stderr, "wasted stir seat %d pot %d level %d state %d frame %u\n", seat, h->index, pot->level, pot->state, w.frame);
            }
            if (stations_decline) return;
            if (stir && pot->state == AI_COOK_POT_HIGHLIGHTED) {
                pot->state = AI_COOK_POT_STIRRING;
                Timer(pot) = 107;
                ++sub4;
            } else if (!stir && decline_lifts > 0) {
                --decline_lifts;
            } else if (!stir && pot->state == AI_COOK_POT_COOKING && pot->level >= lift_level) {
                ++sub5;
                AiCookObject* carrier = Of(AI_COOK_CARRIER, h->index);
                carrier->linked = pot->linked;
                carrier->state = AI_COOK_CARRIER_CARRIED;
                pot->state = AI_COOK_POT_LIFTED;
                s.held = carrier->address;
            }
        } else if (carry == AI_COOK_CARRY_DISH) {
            AiCookObject* carrier = nullptr;
            for (int k = 0; k < 4; ++k)
                if (Of(AI_COOK_CARRIER, k)->address == s.held) carrier = Of(AI_COOK_CARRIER, k);
            AiCookObject* pot = Of(AI_COOK_COOKWARE, carrier->index);
            if (h && h->group == AI_COOK_PLATE) ai_cooking_native_click(seat, AI_COOK_PLATE, h->index, h->linked < 0 ? "SERVE" : "plate already holds food", h->linked < 0, s.x, s.y);
            if (h && h->group == AI_COOK_PLATE && h->linked < 0) {
                ++sub6;
                h->linked = carried;
                h->state = AI_COOK_PLATE_FILLED;
                h->bites = 3;
                Timer(h) = 51;
                carrier->state = AI_COOK_CARRIER_SERVED;
                pot->state = AI_COOK_POT_SERVED;
                Timer(carrier) = 107;
                s.held = 0;
            } else {
                carrier->state = AI_COOK_CARRIER_RETURNED;
                Timer(carrier) = 20;
                s.held = 0;
            }
        } else if (carry == AI_COOK_CARRY_NONE && h && h->group == AI_COOK_PLATE && h->index == seat && h->state == AI_COOK_PLATE_EAT_READY) {
            ai_cooking_native_click(seat, AI_COOK_PLATE, h->index, "EAT", 1, s.x, s.y);
            h->state = AI_COOK_PLATE_EATING;
            Timer(h) = 61;
        }
    }

    void Tick() {
        for (int i = 0; i < w.object_count; ++i) {
            AiCookObject& o = w.objects[i];
            int& t = timers[i];
            if (o.group == AI_COOK_FOOD) {
                if (o.state == AI_COOK_FOOD_SPAWNING && --t <= 0) o.state = AI_COOK_IDLE;
                if (o.state == AI_COOK_FOOD_RELEASED && ai_cooking_is_seasoning(o.item) && --t <= 0) {
                    const int item = o.item, subtype = o.subtype;
                    Remove(&o);
                    Respawn(item, subtype);
                    --i;
                    continue;
                }
                if (o.state == AI_COOK_FOOD_RELEASED && !ai_cooking_is_seasoning(o.item)) o.state = AI_COOK_FOOD_IN_COOKWARE;
            } else if (o.group == AI_COOK_COOKWARE && o.linked >= 0) {
                if (o.state == AI_COOK_POT_PLACED && ++t >= 30) o.state = AI_COOK_POT_COOKING, t = 0;
                else if (o.state == AI_COOK_POT_STIRRING && --t <= 0) o.state = AI_COOK_POT_COOKING, ++o.level, t = 0;
                else if (o.state == AI_COOK_POT_COOKING && o.level == 0 && ++t >= 180) ++o.level, t = 0;
                else if (o.state == AI_COOK_POT_COOKING && (o.level == 1 || o.level == 2) && ++t >= kStirReadyFrames)
                    o.state = AI_COOK_POT_HIGHLIGHTED, t = 0;
                else if (o.state == AI_COOK_POT_HIGHLIGHTED && ++t >= kLevelFrames - kStirReadyFrames)
                    o.state = AI_COOK_POT_COOKING, ++o.level, t = 0;
                else if (o.state == AI_COOK_POT_COOKING && o.level == 3 && ++t >= kLevelFrames) ++o.level, t = 0;
            } else if (o.group == AI_COOK_CARRIER) {
                if (o.state == AI_COOK_CARRIER_SERVED && --t <= 0) {
                    o.state = AI_COOK_IDLE;
                    o.linked = -1;
                    AiCookObject* pot = Of(AI_COOK_COOKWARE, o.index);
                    pot->linked = -1;
                    timers[pot - w.objects] = 25;
                } else if (o.state == AI_COOK_CARRIER_RETURNED && --t <= 0) {
                    o.state = AI_COOK_IDLE;
                    o.linked = -1;
                    Of(AI_COOK_COOKWARE, o.index)->state = AI_COOK_POT_COOKING;
                }
            } else if (o.group == AI_COOK_COOKWARE && o.state == AI_COOK_POT_SERVED && --t <= 0) {
                o.state = AI_COOK_IDLE;
                o.level = -1;
            } else if (o.group == AI_COOK_PLATE) {
                if (o.state == AI_COOK_PLATE_FILLED && --t <= 0) o.state = AI_COOK_PLATE_EAT_READY;
                if (o.state == AI_COOK_PLATE_EATING && --t <= 0) {
                    if (--o.bites <= 0) {
                        AiCookObject* food = Unit(o.linked);
                        o.linked = -1;
                        o.state = AI_COOK_IDLE;
                        o.bites = 0;
                        if (food) Remove(food);
                    } else {
                        o.state = AI_COOK_PLATE_EAT_READY;
                    }
                }
            }
        }
    }

    void Move(int seat, const AiCookInput& in) {
        AiCookSeat& s = w.seats[seat];
        // The cursor acts on the stick two frames late, builds speed only while it stays pushed and stops when it is
        // released (measured in capture 696).
        AiCookInput applied = history[seat][1];
        history[seat][1] = history[seat][0];
        history[seat][0] = in;
        const float m = std::hypot(applied.stick_x, applied.stick_y);
        if (m < 0.2f) {
            speed[seat] = 0;
            run[seat] = 0;
            return;
        }
        speed[seat] = std::min(17.3f, 0.6f * float(++run[seat]) + 0.5f);
        s.x = std::clamp(s.x + applied.stick_x / m * speed[seat], -620.0f, 620.0f);
        s.y = std::clamp(s.y + applied.stick_y / m * speed[seat], -340.0f, 340.0f);
    }

    void Step(int enabled = 1) {
        ++w.frame;
        g_frame = w.frame;
        if (!w.time_frozen) --w.frames_left;
        w.playing = w.frames_left > 0;
        for (int s = 0; s < 4; ++s) w.seats[s].hover_unit = w.seats[s].has_cursor ? Hover(s) : -1;
        if (plate_hover_states)
            for (int i = 0; i < w.object_count; ++i) {
                AiCookObject& p = w.objects[i];
                if (p.group != AI_COOK_PLATE || p.linked >= 0 || (p.state != AI_COOK_IDLE && p.state != 0 && p.state != 1)) continue;
                bool hovered = false;
                for (int s = 0; s < 4; ++s) hovered |= w.seats[s].hover_unit == p.unit;
                p.state = hovered ? 0 : p.state == 0 ? 1 : p.state;
            }
        AiCookInput in[4];
        ai_cooking_frame(&w, enabled, in);
        for (int s = 1; s < 4; ++s) {
            if (w.seats[s].kind != AI_COOK_SEAT_AI) continue;
            if (in[s].button && !prev_button[s]) {
                if (pending[s]) ++presses_while_pending;
                hold_run[s] = 0;
            }
            if (in[s].button) ++hold_run[s];
            if (!in[s].button && prev_button[s]) {
                holds_min = std::min(holds_min, hold_run[s]);
                holds_max = std::max(holds_max, hold_run[s]);
                if (!frozen) Click(s, w.seats[s].hover_unit);
            }
            w.seats[s].press_latch = in[s].button;
            const float dx = w.seats[s].x - last_px[s], dy = w.seats[s].y - last_py[s];
            if (std::hypot(dx, dy) >= 4.0f && dx * last_dx[s] + dy * last_dy[s] < 0.0f) ++reversals;
            if (dx != 0.0f || dy != 0.0f) last_dx[s] = dx, last_dy[s] = dy;
            last_px[s] = w.seats[s].x, last_py[s] = w.seats[s].y;
            prev_button[s] = in[s].button;
            AiCookSeatStatus status = {};
            if (ai_cooking_seat_status(s, &status) && !std::strcmp(status.action, "NONE") && (in[s].stick_x != 0.0f || in[s].stick_y != 0.0f))
                ++stale_stick_frames;
            if (in[s].button && hold_run[s] == 1 && (!std::strcmp(status.action, "STIR") || !std::strcmp(status.action, "REMOVE_DISH")))
                ++station_presses;
            Move(s, in[s]);
        }
        Tick();
    }
};

void PendingSink(int seat, const char* event, const char* fields);
int Field(const std::string& fields, const char* key);
Model* g_model = nullptr;
void PendingSink(int seat, const char* event, const char* fields) {
    Sink(seat, event, fields);
    if (!g_model || seat < 0 || seat > 3) return;
    if (!std::strcmp(event, "BUTTON_RELEASE_REQUESTED")) g_model->pending[seat] = 1;
    if (!std::strcmp(event, "NATIVE_ACTION_RESULT") || !std::strcmp(event, "FAIL")) g_model->pending[seat] = 0;
}

void SetFoodTable() {
    AiCookFood table[40] = {};
    for (int i = 5; i < 40; ++i) {
        table[i].level_frames[0] = table[i].level_frames[1] = table[i].level_frames[2] = kLevelFrames;
        table[i].total_frames = 3 * kLevelFrames;
        table[i].value = 1000 + 100 * i;
        for (int v = 0; v < 2; ++v) {
            const int bonus[4] = {800, 200, 200, 200};
            std::memcpy(table[i].bonus[v], bonus, sizeof(bonus));
        }
        for (float& m : table[i].seasoning) m = 1.2f;
    }
    for (int item : {119, 123, 129}) {
        const int rare[4] = {2000, 800, 300, 400};
        for (int v = 0; v < 2; ++v) std::memcpy(table[item - 113].bonus[v], rare, sizeof(rare));
    }
    table[127 - 113].special = 1;
    ai_cooking_set_food_table(table, 113, 40);
}

AiCookCamp Camp(uint32_t seed) {
    AiCookCamp camp = {};
    camp.seed = seed;
    camp.session = 1;
    camp.camp = "A";
    camp.build = "test";
    camp.forget_previous = 1;
    return camp;
}

// Gives the listed seats these profiles in the next camps (seat, profile); the random assignment returns on destruction.
struct Forced {
    Forced(std::initializer_list<std::pair<int, int>> profiles) {
        int8_t forced[4] = {-1, -1, -1, -1};
        for (const auto& p : profiles) forced[p.first] = int8_t(p.second);
        ai_cooking_set_profiles_for_tests(forced);
    }
    ~Forced() { ai_cooking_set_profiles_for_tests(nullptr); }
};

// Three companions cook whole cycles through the verified contracts: pick, place, stir, remove, serve, eat.
void ContractCampTest(uint32_t seed) {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(3);
    g_model = &model;
    const AiCookCamp camp = Camp(seed);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        // The player's own dish in cookware 3 is never touched by a companion.
        AiCookObject* human_pot = model.Of(AI_COOK_COOKWARE, 3);
        human_pot->linked = 500;
        human_pot->placer = 0;
        human_pot->level = 1;
        human_pot->state = AI_COOK_POT_COOKING;
        for (int frame = 0; frame < 5990; ++frame) model.Step();
        ai_cooking_print_summary(&model.w);
    }
    g_model = nullptr;
    std::set<int> profiles;
    for (int seat = 1; seat <= 3; ++seat) {
        const AiCookSeatSummary* s = ai_cooking_summary(seat);
        profiles.insert(s->profile);
        std::printf("AI Cooking contract camp: seat %d flow %d picked %u placed %u stirs %u/%u removed %u served %u seasoning %u/%u "
                    "cycles %u failures %u eat clicks %u bites %u\n",
                    seat, s->profile + 1, s->picked, s->placed, s->stirs_accepted, s->stirs_attempted, s->removed, s->served,
                    s->seasonings_accepted, s->seasonings_attempted, s->cycles_completed, s->failures, s->eat_clicks, s->eaten_bites);
        CHECK(s->picked >= 1 && s->placed >= 1 && s->removed >= 1 && s->served >= 1);
        CHECK(s->stirs_accepted >= 1);
        CHECK(s->cycles_completed >= 1);
        CHECK(s->confirmed <= s->requested);
        // The player never eats in this model, so the first meal on the player's plate fills it for the rest of the camp:
        // the Host Helper serves the player unless another companion already did.
        if (s->profile == 1) {
            unsigned to_player = 0;
            for (int other = 1; other <= 3; ++other) to_player += ai_cooking_summary(other)->served_to[0];
            CHECK(to_player >= 1);
        }
        if (s->profile == 4) {
            int recipients = 0;
            for (int r = 0; r < 4; ++r) recipients += s->served_to[r] > 0;
            CHECK(recipients >= 2);
            if (recipients < 2)
                std::printf("party support served %u/%u/%u/%u\n", s->served_to[0], s->served_to[1], s->served_to[2], s->served_to[3]);
        }
        if (s->profile == 0 || s->profile == 3) CHECK(s->seasonings_accepted >= 1);
    }
    CHECK(profiles.size() == 3);
    CHECK(model.presses_while_pending == 0);
    CHECK(model.holds_min >= 5 && model.holds_max <= 8 + 18);
    if (std::getenv("DCP_AI_COOKING_TEST_VERBOSE")) {
        std::printf("holds %d..%d\n", model.holds_min, model.holds_max);
        int shown = 0;
        for (const Event& e : g_events)
            if ((e.name == "FAIL" || e.name == "CONFIRM" || e.name == "TARGET_REJECTED" || e.name == "REPLAN") && shown++ < 60)
                std::printf("seat %d %s %s\n", e.seat, e.name.c_str(), e.fields.c_str());
    }
    CHECK(Count("CONFIRM") > 0 && Count("FLOW_ASSIGNED") == 3 && Count("CAMP_REPORT") == 1 && Count("SEAT_REPORT") == 3);
    CHECK(Count("DISH_STATE") > 0 && Count("CANDIDATES") > 0 && Count("PLAN") > 0 && Count("HOVER_EXPECTED") > 0);
    // The player's dish stayed untouched and nobody served onto an occupied plate.
    AiCookObject* human_pot = model.Of(AI_COOK_COOKWARE, 3);
    CHECK(human_pot->linked == 500 && human_pot->placer == 0);
    for (const Event& e : g_events)
        if (e.name == "NATIVE_ACTION_REQUEST" || e.name == "RESERVATION") CHECK(e.fields.find("\"pot\":3,") == std::string::npos);
    int seasoning_released = 0, seasoning_applied = Count("SEASONING_APPLIED");
    for (const Event& e : g_events)
        seasoning_released += e.name == "CONFIRM" && e.fields.find("\"native_action\":\"APPLY_SEASONING\"") != std::string::npos;
    CHECK(seasoning_applied <= seasoning_released);
    CHECK(Count("EAT_OBSERVED") >= 1);
    CHECK(model.stale_stick_frames == 0);
    CHECK(model.stir_wasted <= 1);  // a press can land just as the model's stir window ends
    CHECK(model.reversals <= 12);
    CHECK(Count("STATION_HANDLER_ENTERED") - Count("STATION_HANDLER_REJECTED") == model.sub14_stir + model.sub14_remove);
    unsigned served_total = 0;
    for (int seat = 1; seat <= 3; ++seat) served_total += ai_cooking_summary(seat)->served;
    CHECK(model.sub4 >= 1 && model.sub5 >= 1 && served_total <= unsigned(model.sub6));
    CHECK(Count("ACTION_METRICS") >= Count("CONFIRM"));
    CHECK(Count("DISH_TIMING") >= 2 * Count("SEAT_REPORT"));
    for (const Event& e : g_events) {
        CHECK(e.name != "RECOVER" || e.fields.find("left cookware") == std::string::npos);
        CHECK(e.name != "DISH_STATE" || e.fields.find("\"food_unit\":-1") == std::string::npos);
    }
    {
        unsigned fed[4] = {};
        for (int seat = 1; seat <= 3; ++seat)
            for (int r = 0; r < 4; ++r) fed[r] += ai_cooking_summary(seat)->served_to[r];
        CHECK(fed[1] >= 1 && fed[2] >= 1 && fed[3] >= 1);
    }
    unsigned serves = 0, serve_frames = 0, serve_max = 0;
    for (int seat = 1; seat <= 3; ++seat) {
        const AiCookSeatSummary* s = ai_cooking_summary(seat);
        serves += s->served, serve_frames += s->serve_frames, serve_max = std::max(serve_max, s->serve_frames_max);
    }
    std::printf("AI Cooking serving: %u serves, mean %.0f frames, max %u, direction reversals %d\n", serves,
                serves ? double(serve_frames) / serves : 0.0, serve_max, model.reversals);
    CHECK(serves && serve_frames / serves <= 150 && serve_max <= 330);
    CHECK(Count("NATIVE_ACTION_CONFIRMED") == Count("CONFIRM"));
    unsigned stirs = 0, removals = 0, serves_confirmed = 0;
    for (int seat = 1; seat <= 3; ++seat) {
        const AiCookSeatSummary* s = ai_cooking_summary(seat);
        CHECK(s->handler_entered >= s->stirs_accepted + s->removed + s->served);
        stirs += s->stirs_accepted;
        removals += s->removed;
        serves_confirmed += s->served;
    }
    CHECK(stirs >= 3 && removals >= 3 && serves_confirmed >= 3);
}

// Plate points: strict carry contexts, interior points over edge points, confirmed points first, kept for the same layout
// and dropped for another.
void PlateCacheTest() {
    SetFoodTable();
    ai_cooking_forget_hover();
    Model first(2);
    const AiCookCamp camp = Camp(5);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &first.w);
    }
    auto learn = [&](Model& m, int plate_seat, float x, float y, int held_dish) {
        for (int repeat = 0; repeat < 3; ++repeat) {
            AiCookSeat& s = m.w.seats[1];
            s.x = x, s.y = y;
            s.hover_unit = 135 + plate_seat;
            s.held = 0;
            if (held_dish) {
                AiCookObject* carrier = m.Of(AI_COOK_CARRIER, 0);
                carrier->state = AI_COOK_CARRIER_CARRIED;
                carrier->linked = 140;
                s.held = carrier->address;
            }
            ai_cooking_learn_hover(&m.w);
            AiCookObject* carrier = m.Of(AI_COOK_CARRIER, 0);
            carrier->state = AI_COOK_IDLE;
            carrier->linked = -1;
        }
    };
    // Plate 1 is seen at its edge (near plate 2) and in its middle; plate 2 near plate 1.
    learn(first, 1, -40, 200, 1);
    learn(first, 1, 20, 200, 1);
    learn(first, 1, 80, 200, 1);
    learn(first, 2, 120, 200, 1);
    learn(first, 2, 200, 200, 1);
    float x = 0, y = 0;
    CHECK(ai_cooking_learned_point(136, AI_COOK_CARRY_DISH, &x, &y) && x == 20.0f);
    CHECK(ai_cooking_learned_point(137, AI_COOK_CARRY_DISH, &x, &y) && x == 200.0f);
    // Empty-cursor hovers do not stand in for a carried dish unless nothing else is known.
    learn(first, 3, 400, 150, 0);
    CHECK(ai_cooking_learned_point(138, AI_COOK_CARRY_NONE, &x, &y) && x == 400.0f);
    CHECK(ai_cooking_learned_point(138, AI_COOK_CARRY_DISH, &x, &y) && x == 400.0f);
    CHECK(!ai_cooking_learned_point(138, AI_COOK_CARRY_FOOD, &x, &y));

    // A second camp of the same layout keeps the points under new unit ids; another party does not.
    Model second(2);
    for (int s = 0; s < 4; ++s) second.w.seats[s].hover_unit = -1;
    for (int i = 0; i < second.w.object_count; ++i)
        if (second.w.objects[i].unit >= 135 && second.w.objects[i].unit <= 138) second.w.objects[i].unit += 100;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &second.w);
    }
    CHECK(ai_cooking_learned_point(236, AI_COOK_CARRY_DISH, &x, &y) && x == 20.0f);
    Model third(3);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &third.w);
    }
    CHECK(!ai_cooking_learned_point(136, AI_COOK_CARRY_DISH, &x, &y));
    ai_cooking_forget_hover();
}

// Cookware cleanup after serving, the empty-slot bookkeeping and recipient choice, on the contract model.
void LateCampTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1, 1700);
    g_model = &model;
    Forced forced({{1, 5}});
    const uint32_t seed = 1;
    const AiCookCamp camp = Camp(seed);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 1690; ++frame) model.Step();
    }
    g_model = nullptr;
    const AiCookSeatSummary* s = ai_cooking_summary(1);
    CHECK(s->profile == 5 && s->picked >= 1 && s->served >= 1);
    CHECK(model.stir_wasted == 0);
}

// Estimates against capture 696: level 3 runs its full table time, levels 1 and 2 end at a prompt stir (item 124 reached
// removal in 1034-1091 frames, item 123 in 684, item 126 in 804).
void EstimateTest() {
    AiCookFood table[40] = {};
    for (int i = 5; i < 40; ++i) {
        table[i] = {{kLevelFrames, kLevelFrames, kLevelFrames}, 3 * kLevelFrames, 1000, 0, {}, {}};
    }
    table[124 - 113] = {{300, 300, 640}, 1240, 1500, 0, {}, {}};
    table[123 - 113] = {{640, 640, 300}, 1580, 5000, 0, {}, {}};
    ai_cooking_set_food_table(table, 113, 40);
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    g_model = &model;
    Forced forced({{1, 0}});
    const AiCookCamp camp = Camp(1);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 3500; ++frame) model.Step();
    }
    g_model = nullptr;
    // The first estimate of an item uses the prior stir probability of 35%: 180 frames to level 1, each stirrable level
    // between its stirred time (170) and its table time, then lift 60 and serve 120 plus 180 to pick and place.
    int seen124 = 0, seen123 = 0;
    for (const Event& e : g_events) {
        if (e.name != "TARGET_SELECTED" || e.fields.find("\"estimated_frames\"") == std::string::npos) continue;
        const bool is124 = e.fields.find("\"item\":124,") != std::string::npos, is123 = e.fields.find("\"item\":123,") != std::string::npos;
        const int estimate = Field(e.fields, "estimated_frames");
        const int best = 180 + 180 + 2 * 170 + 60 + 120;
        if (is124) {
            ++seen124;
            CHECK(estimate > best - 1 && estimate <= 180 + 180 + 600 + 60 + 120);
        }
        if (is123) {
            ++seen123;
            CHECK(estimate > best - 1 && estimate <= 180 + 180 + 1280 + 60 + 120);
        }
        CHECK(estimate > 780 || estimate == best);
    }
    CHECK(seen124 + seen123 >= 1);
    int ordered = 0;
    for (const Event& e : g_events) {
        if (e.name != "RECIPE_SELECTED") continue;
        const int best = Field(e.fields, "estimate_best_frames"), expected = Field(e.fields, "estimate_expected_frames"),
                  conservative = Field(e.fields, "estimate_conservative_frames");
        CHECK(best <= expected && expected <= conservative);
        CHECK(expected > best || best == conservative);
        ++ordered;
    }
    CHECK(ordered >= 1);
    SetFoodTable();
}

// The Multitasking Cook leaves a cookware for an active player and uses it once the player has been idle.
void HumanReserveTest() {
    SetFoodTable();
    int blocked[2] = {};
    for (int active = 0; active < 2; ++active) {
        g_events.clear();
        ai_cooking_set_event_sink(PendingSink);
        Model model(3);
        g_model = &model;
        Forced forced({{1, 2}, {2, 0}, {3, 1}});
        const uint32_t seed = 1;
        const AiCookCamp camp = Camp(seed);
        int most[4] = {};
        {
            Quiet quiet;
            ai_cooking_begin(&camp, &model.w);
            for (int frame = 0; frame < 3000; ++frame) {
                if (active) model.w.seats[0].x = float((frame / 30) % 2) * 30.0f;
                model.Step();
                for (int seat = 1; seat <= 3; ++seat) {
                    int own = 0;
                    // A served dish leaves its cookware linked for a moment of cleanup; it no longer cooks.
                    for (int k = 0; k < 4; ++k)
                        own += model.Of(AI_COOK_COOKWARE, k)->linked >= 0 && model.Of(AI_COOK_COOKWARE, k)->placer == seat &&
                               model.Of(AI_COOK_COOKWARE, k)->state != AI_COOK_POT_SERVED;
                    most[seat] = std::max(most[seat], own);
                }
            }
        }
        g_model = nullptr;
        int multitasker = 1;
        for (int seat = 1; seat <= 3; ++seat) multitasker = ai_cooking_summary(seat)->profile == 2 ? seat : multitasker;
        CHECK(ai_cooking_summary(multitasker)->profile == 2);
        int blocked_by_player = 0;
        for (const Event& e : g_events)
            blocked_by_player += e.name == "SECOND_COOKWARE_REJECTED" && e.fields.find("\"player_reserve\":1") != std::string::npos;
        blocked[active] = blocked_by_player;
        CHECK(!active || (blocked_by_player >= 1 && most[multitasker] == 1));
        CHECK(active || blocked[0] < 3);
    }
}

// Alone at the camp the Multitasking Cook runs two dishes at once.
void MultitaskingTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    g_model = &model;
    Forced forced({{1, 2}});
    const uint32_t seed = 1;
    const AiCookCamp camp = Camp(seed);
    int most = 0;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 5990; ++frame) {
            model.Step();
            int own = 0;
            for (int k = 0; k < 4; ++k) own += model.Of(AI_COOK_COOKWARE, k)->placer == 1 && model.Of(AI_COOK_COOKWARE, k)->linked >= 0;
            most = std::max(most, own);
        }
    }
    g_model = nullptr;
    CHECK(ai_cooking_summary(1)->profile == 2);
    CHECK(most == 2);
    CHECK(ai_cooking_summary(1)->served >= 2 && ai_cooking_summary(1)->failures <= 4);
    CHECK(model.presses_while_pending == 0);
}

// A game that never answers: no confirmation is ever claimed, retries are bounded and the flow replans.
// Capture 693 and 695 against the station controls: every successful human stir and removal click lies on its control,
// no CPU press of the failed session lies on the control it meant.
void StationGeometryTest() {
    struct Click {
        int station;
        int control;
        float x, y;
    };
    static const float kStations[4] = {-235, -65, 105, 275};
    const Click human[] = {{0, 0, -368.49f, -141.95f}, {1, 0, -110.49f, -141.95f}, {2, 0, 99.51f, -141.95f},
                           {3, 0, 290.92f, -143.87f},  {0, 1, -231.88f, -193.79f}, {0, 1, -252.37f, -165.62f},
                           {1, 1, -7.54f, -173.75f},   {1, 1, 12.09f, -170.95f},   {2, 1, 220.79f, -167.52f},
                           {3, 1, 415.3f, -169.08f}};
    const Click cpu[] = {{3, 0, 293.0f, -23.5f},  {2, 0, 127.5f, -4.7f},   {3, 0, 277.2f, -18.0f},  {0, 0, -216.0f, -110.4f},
                         {0, 0, -207.4f, -102.0f}, {3, 0, 263.3f, -6.9f},   {2, 0, 104.5f, -6.0f},   {2, 0, 157.3f, -17.3f},
                         {0, 1, -209.4f, -35.5f}, {0, 1, -206.1f, -37.7f}, {0, 1, -203.3f, -40.6f}, {3, 1, 277.5f, 3.1f}};
    for (const Click& c : human) {
        float r[2][4];
        StationControls(kStations[c.station], r);
        CHECK(InControl(r[c.control], c.x, c.y, 10.0f));
    }
    for (const Click& c : cpu) {
        float r[2][4];
        StationControls(kStations[c.station], r);
        CHECK(!InControl(r[c.control], c.x, c.y));
    }
}

// Station handlers that take the click but whose command changes nothing: diagnosed, bounded, never endless clicking.
void StationDeclineTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    model.stations_decline = 1;
    g_model = &model;
    const AiCookCamp camp = Camp(11);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 5990; ++frame) model.Step();
    }
    g_model = nullptr;
    int rejected = 0, backoff = 0;
    for (const Event& e : g_events) {
        rejected += e.name == "FAIL_DIAGNOSIS" && e.fields.find("NATIVE_ACTION_REJECTED") != std::string::npos;
        backoff += e.name == "RECOVER" && e.fields.find("BACK_OFF") != std::string::npos;
    }
    CHECK(rejected >= 1 && backoff >= 1);
    CHECK(model.station_presses <= 30);
    CHECK(ai_cooking_summary(1)->placed >= 1 && ai_cooking_summary(1)->removed == 0);
}

void UnresponsiveGameTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    model.frozen = 1;
    g_model = &model;
    const AiCookCamp camp = Camp(42);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 3000; ++frame) model.Step();
    }
    g_model = nullptr;
    CHECK(Count("CONFIRM") == 0 && Count("NATIVE_ACTION_RESULT") == 0);
    CHECK(Count("FAIL") >= 2 && Count("RECOVER") >= 2);
    CHECK(Count("BUTTON_PRESS_REQUESTED") < 60);
    CHECK(model.presses_while_pending == 0);
    const AiCookSeatSummary* s = ai_cooking_summary(1);
    CHECK(s->picked == 0 && s->confirmed == 0 && s->failures >= 2);
}

// Only cookware 0 is free and the native hover over it first reports cookware 1: the companion never releases on the
// wrong unit, searches, and places into cookware 0.
void HoverMismatchTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    for (int k = 1; k < 4; ++k) {
        AiCookObject* busy = model.Of(AI_COOK_COOKWARE, k);
        busy->linked = 600 + k;
        busy->placer = 0;
        busy->level = 1;
        busy->state = AI_COOK_POT_COOKING;
    }
    model.hover_lies = 60;
    g_model = &model;
    const AiCookCamp camp = Camp(7);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 2000; ++frame) model.Step();
    }
    g_model = nullptr;
    const AiCookObject* pot0 = model.Of(AI_COOK_COOKWARE, 0);
    CHECK(ai_cooking_summary(1)->placed >= 1 && pot0->placer == 1);
    for (int k = 1; k < 4; ++k) CHECK(model.Of(AI_COOK_COOKWARE, k)->linked == 600 + k);
    CHECK(model.hover_lies == 0);
    int mismatches = 0;
    for (const Event& e : g_events)
        mismatches += e.name == "HOVER_ACTUAL" && e.fields.find("\"expected_unit\":131,\"actual_unit\":132") != std::string::npos;
    CHECK(mismatches >= 1);
}

// Near the end of the camp no new dish is started.
void TimerTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(2, 700);
    g_model = &model;
    const AiCookCamp camp = Camp(99);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 690; ++frame) model.Step();
    }
    g_model = nullptr;
    CHECK(ai_cooking_summary(1)->picked == 0 && ai_cooking_summary(2)->picked == 0);
    int finishing = 0;
    for (const Event& e : g_events)
        finishing += (e.name == "WAIT" || e.name == "CANDIDATES") && e.fields.find("finish before the timer") != std::string::npos;
    CHECK(finishing >= 1);
    for (const Event& e : g_events)
        if (e.name == "NATIVE_ACTION_REQUEST") CHECK(e.fields.find("\"action\":\"PICK_INGREDIENT\"") == std::string::npos);
}

void SettingTest() {
    ai_cooking_set_enabled(0);
    CHECK(!ai_cooking_enabled());
    ai_cooking_set_enabled(5);
    CHECK(ai_cooking_enabled() == 1);
    ai_cooking_set_enabled(0);
    SetFoodTable();
    ai_cooking_set_event_sink(Sink);
    Model model(3);
    const AiCookCamp camp = Camp(3);
    Quiet quiet;
    ai_cooking_begin(&camp, &model.w);
    for (int frame = 0; frame < 200; ++frame) model.Step(0);
    CHECK(ai_cooking_driven_mask() == 0);
}

bool ReadBootImage(const fs::path& path, std::vector<uint8_t>* image) {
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

void RecipeTableTest(const std::vector<uint8_t>& image);
void RecipeFormulaTest(const std::vector<uint8_t>& image);
void RecipeScoringTest(const std::vector<uint8_t>& image);

void FoodTableTest(const std::vector<uint8_t>& image) {
    AiCookFood table[64];
    int first = 0;
    const uint64_t at = ai_cooking_find_food_table(image.data(), image.size());
    CHECK(at == 0xbda4d0);
    CHECK(ai_cooking_read_food_table(image.data(), image.size(), at + 4, table, 64, &first) == 0);
    CHECK(ai_cooking_read_food_table(image.data(), 16, at, table, 64, &first) == 0);
    CHECK(ai_cooking_read_food_table(image.data(), image.size(), 0, table, 64, &first) == 0);
    CHECK(ai_cooking_read_food_table(image.data(), image.size(), at, table, 64, &first) == 40 && first == 113);
    // The per-level times the capture measured: item 127 420/420/420, item 124 300/300/640, item 129 640/640/300.
    CHECK(table[127 - 113].level_frames[0] == 420 && table[127 - 113].level_frames[2] == 420 && table[127 - 113].special);
    CHECK(table[124 - 113].level_frames[1] == 300 && table[124 - 113].level_frames[2] == 640);
    CHECK(table[129 - 113].level_frames[0] == 640 && table[129 - 113].level_frames[2] == 300 && !table[129 - 113].special);
    CHECK(table[151 - 113].value == 15000 && table[0].total_frames == 0);
}

const char* const kAllBuilds[] = {"CUSA10454-1.00", "CUSA10454-1.01", "CUSA07001-1.00", "CUSA07001-1.02",
                                  "CUSA07001-1.03", "CUSA10209-1.00", "CUSA10209-1.02", "CUSA10487-1.03"};

std::vector<uint8_t> ReadFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// An image with room for the hook stubs right after it, as the loader lays it out.
struct Patchable {
    std::vector<uint8_t> memory;
    uint64_t size = 0;
    explicit Patchable(const std::vector<uint8_t>& image) : memory(image.size() + 0x10000), size(image.size()) {
        std::memcpy(memory.data(), image.data(), image.size());
    }
    uint8_t* stubs() { return memory.data() + size; }
};

// Refusals that need no game file: a supported build whose image lacks the camp code, an unsupported build, and the
// install's own checks, none of which may leave a patched byte behind.
void LocatorRefusalTests() {
    for (const char* game : kAllBuilds) CHECK(ai_cooking_stub_bytes(game) == AI_COOK_SITE_COUNT * guest_hook_stub_size());
    for (const char* game : {"CUSA10454-1.00", "CUSA10454-1.01", "CUSA07001-1.00", "CUSA07001-1.02", "CUSA07001-1.03", "CUSA10209-1.00"})
        CHECK(ai_cooking_build_known(game));
    CHECK(!ai_cooking_build_known("CUSA10209-1.02") && !ai_cooking_build_known("CUSA10487-1.03"));
    CHECK(ai_cooking_stub_bytes(nullptr) == 0 && ai_cooking_stub_bytes("CUSA99999-1.00") == 0);
    std::vector<uint8_t> blank(0x40000, 0x90);
    AiCookSites sites;
    CHECK(ai_cooking_locate(blank.data(), blank.size(), "CUSA99999-1.00", &sites) != nullptr);
    for (const char* game : kAllBuilds) {
        const char* why = ai_cooking_locate(blank.data(), blank.size(), game, &sites);
        CHECK(why && std::strstr(why, "not found"));
    }
    CHECK(ai_cooking_find_food_table(blank.data(), blank.size()) == 0);
    // Two copies of a food table are ambiguous; one is found.
    std::vector<uint8_t> tables(0x2000);
    for (int copy = 0; copy < 2; ++copy)
        for (int32_t i = 0; i < 40; ++i) std::memcpy(tables.data() + 0x100 + copy * 0xe00 + i * 0x54, &i, 4);
    CHECK(ai_cooking_find_food_table(tables.data(), tables.size()) == 0);
    CHECK(ai_cooking_find_food_table(tables.data(), 0x100 + 40 * 0x54) == 0x100);
    CHECK(ai_cooking_find_food_table(tables.data(), 0x100 + 40 * 0x54 - 1) == 0);
    Patchable image(blank);
    const std::vector<uint8_t> before = image.memory;
    CHECK(!ai_cooking_install(image.memory.data(), image.size, 0, "CUSA10454-1.00", 0, nullptr, "the camp sites were not found",
                              image.stubs(), 0x10000));
    CHECK(!ai_cooking_install(image.memory.data(), image.size, 0, "CUSA99999-1.00", 0, &sites, nullptr, image.stubs(), 0x10000));
    CHECK(image.memory == before && !ai_cooking_available());
}

// What the executor depends on in the camp code, at US 1.00 offsets.
struct Evidence {
    uint32_t offset;
    std::vector<uint8_t> bytes;
};
const Evidence kEvidence[] = {
    {0x37da03, {0x80, 0x7b, 0x5b, 0xaa, 0x75, 0x08, 0x80, 0x7b, 0x5c, 0x00}},
    {0x4b0680, {0x48, 0x8b, 0x87, 0x38, 0x02, 0x00, 0x00, 0xc3}},
    {0x4c2040, {0x83, 0xbf, 0x10, 0x06, 0x00, 0x00, 0x00, 0x0f, 0x94, 0xc0}},
    {0x37d095, {0xc6, 0x83, 0x14, 0x06, 0x00, 0x00, 0x00}},
    {0x37d038, {0x41, 0x0f, 0xb6, 0x45, 0x5c, 0x48, 0x83, 0xf8, 0x03}},
    {0x39af88, {0x80, 0xb8, 0xbb, 0x01, 0x00, 0x00, 0x00}},
    {0x399d61, {0xbe, 0x04, 0x00, 0x00, 0x00, 0x48, 0x89, 0xdf, 0xe8}},
    // The cursor's pressed value is action 0x2a, the click the release edge of its latch at controller +0xb1b.
    {0x39af5a, {0xbe, 0x2a, 0x00, 0x00, 0x00}},
    {0x39b22a, {0x41, 0x80, 0xbc, 0x24, 0x1b, 0x0b, 0x00, 0x00, 0x00}},
    // An action's raw buttons are int32 at +0, its source pointer at +0x28 decides alone (0x44930).
    {0x44a20, {0x48, 0x63, 0x04, 0xb2}},
    {0x449d4, {0x49, 0x8b, 0x84, 0x16, 0xc8, 0x00, 0x00, 0x00}},
    // The touch point: position +0x3f0 (interface +0x430 - 0x40) plus hit offset +0x2c00, z folded into y.
    {0x28c159, {0x48, 0x8b, 0x43, 0xc0}},
    {0x28c161, {0xc5, 0xfa, 0x10, 0x83, 0xd0, 0x27, 0x00, 0x00}},
    {0x4a480, {0xc5, 0xfa, 0x10, 0x46, 0x04, 0x8b, 0x06, 0xc5, 0xfa, 0x58, 0x46, 0x08}},
    // The camp object constructor puts the touchable interface at +0x430 and the held interface at +0x3e8.
    {0x37ecc8, {0x48, 0x8d, 0x90, 0xe8, 0x14, 0x00, 0x00}},
    // The station click handler: cookware level above 0, the stir control (+0x3bbc) only while the level is below
    // 3, the remove control (+0x3bd0), then sub 14; the station initializer's control offsets (+-50, -50).
    {0x3816af, {0x41, 0x80, 0xbd, 0xc2, 0x38, 0x00, 0x00, 0x00}},
    {0x37b603, {0x41, 0x80, 0xbd, 0xc2, 0x38, 0x00, 0x00, 0x03}},
    {0x381739, {0xc4, 0xc1, 0x78, 0x2e, 0x84, 0x24, 0xbc, 0x3b, 0x00, 0x00}},
    {0x38178b, {0xc4, 0xc1, 0x78, 0x2e, 0x84, 0x24, 0xd0, 0x3b, 0x00, 0x00}},
    {0x381857, {0xc6, 0x85, 0xb6, 0xfe, 0xff, 0xff, 0x0e}},
    {0x37f5db, {0x48, 0xb8, 0x00, 0x00, 0x48, 0x42, 0x00, 0x00, 0x48, 0xc2}},
    // The plate handler: a carried carrier serves; with an empty cursor only the plate's owner eats.
    {0x389aea, {0x41, 0x8b, 0x87, 0xb8, 0x07, 0x00, 0x00, 0x83, 0xe0, 0xfc, 0x83, 0xf8, 0x04}},
    {0x389dfb, {0x41, 0x8b, 0x85, 0xb8, 0x07, 0x00, 0x00, 0x83, 0xc0, 0xf4, 0x44, 0x39}},
};

// Locates a real image, checks the hooks' shape and installs them on a copy: the patched sites jump to the stubs, and a
// changed site byte or a stub area too small leaves the image untouched.
bool LocateAndInstall(const std::vector<uint8_t>& image, const char* game, const char* label, AiCookSites* sites) {
    const char* why = ai_cooking_locate(image.data(), image.size(), game, sites);
    CHECK(why == nullptr);
    if (why) {
        std::printf("AI Cooking: %s (%s): %s\n", label, game, why);
        return false;
    }
    const uint32_t others[][2] = {{0x378862, 6}, {0x4300ef, 5}};  // Voice Language camp cue, Boss Battle town return (US)
    for (int i = 0; i < AI_COOK_SITE_COUNT; ++i) {
        const uint8_t length = i == AI_COOK_SITE_PAD_AXIS ? 7 : i == AI_COOK_SITE_CURSOR_GATE || i == AI_COOK_SITE_TOUCH_GATE ? 8
                               : i >= AI_COOK_SITE_HUMAN_TOUCH_A && i <= AI_COOK_SITE_CONFIRM_PAD                      ? 5
                                                                                                                       : 6;
        CHECK(std::memcmp(image.data() + sites->sites[i], sites->originals[i], length) == 0);
        if (i >= AI_COOK_SITE_HUMAN_TOUCH_A && i <= AI_COOK_SITE_CONFIRM_PAD) CHECK(sites->originals[i][0] == 0xe8);
        if (std::string(game).rfind("CUSA10454", 0) == 0)
            for (const auto& o : others) CHECK(sites->sites[i] + length <= o[0] || o[0] + o[1] <= sites->sites[i]);
    }
    AiCookFood table[64];
    int first = 0;
    CHECK(ai_cooking_read_food_table(image.data(), image.size(), sites->food_table, table, 64, &first) == 40 && first == 113);
    Patchable copy(image);
    const std::vector<uint8_t> pristine = copy.memory;
    AiCookSites changed = *sites;
    changed.originals[AI_COOK_SITE_PLATE_CLICK][0] ^= 0xff;
    CHECK(!ai_cooking_install(copy.memory.data(), copy.size, 0, game, 0, &changed, nullptr, copy.stubs(), 0x10000));
    CHECK(!ai_cooking_install(copy.memory.data(), copy.size, 0, game, 0, sites, nullptr, copy.stubs(), guest_hook_stub_size()));
    CHECK(!ai_cooking_install(copy.memory.data(), copy.size, 0, game, 1, sites, nullptr, copy.stubs(), 0x10000));
    CHECK(copy.memory == pristine && !ai_cooking_available());
    CHECK(ai_cooking_install(copy.memory.data(), copy.size, 0, game, 0, sites, nullptr, copy.stubs(), 0x10000));
    CHECK(ai_cooking_available());
    for (int i = 0; i < AI_COOK_SITE_COUNT; ++i) CHECK(copy.memory[sites->sites[i]] == 0xe9);
    // Patched code is not the verified code any more: a second locate refuses.
    AiCookSites again;
    const std::vector<uint8_t> patched(copy.memory.begin(), copy.memory.begin() + int64_t(copy.size));
    CHECK(ai_cooking_locate(patched.data(), patched.size(), game, &again) != nullptr);
    ai_cooking_select_build_for_tests(nullptr);
    return true;
}

// The eight-build summary the test prints: each build's hook sites, the game's recipe tables read from its image and a
// simulated camp, and whether the image was the build's real executable or a synthetic fixture.
struct BuildRow {
    const char* game = nullptr;
    const char* evidence = "no image";
    int hooks = -1, recipes = -1, camp = -1;
    std::string signatures = "not checked";
    int checks = 0, failures = 0;
};
BuildRow g_rows[8];
int g_sessions = -1;
bool g_require_images = false;

BuildRow& Row(const char* game) {
    for (BuildRow& row : g_rows)
        if (row.game && !std::strcmp(row.game, game)) return row;
    std::abort();
}

int Combine(int a, int b) { return a < 0 ? b : b < 0 ? a : (a && b); }

template <typename F>
int Section(BuildRow& row, F&& run) {
    const int checks = g_checks, failures = g_failures;
    const bool ok = run();
    row.checks += g_checks - checks;
    row.failures += g_failures - failures;
    return ok && g_failures == failures;
}

bool NativeLifecycleTest(const char* game);

bool RecipeChecks(const std::vector<uint8_t>& image) {
    RecipeTableTest(image);
    RecipeFormulaTest(image);
    RecipeScoringTest(image);
    return true;
}

// The image as a build whose code and data moved by `shift` bytes; relative calls and RIP references move with it.
std::vector<uint8_t> Shifted(const std::vector<uint8_t>& image, size_t shift) {
    std::vector<uint8_t> moved(shift, 0xcc);
    moved.insert(moved.end(), image.begin(), image.end());
    return moved;
}

uint64_t CallTarget(const std::vector<uint8_t>& image, uint32_t at) {
    int32_t rel;
    std::memcpy(&rel, image.data() + at + 1, sizeof(rel));
    return uint64_t(int64_t(at) + 5 + rel);
}

// A real image changed in one place for each refusal of the locator, and refused installs: nothing is left patched.
bool LocatorFailureFixtures(const std::vector<uint8_t>& image, const char* game, const AiCookSites& sites) {
    auto refuse = [game](const std::vector<uint8_t>& bytes, const char* expected) {
        AiCookSites out;
        const char* why = ai_cooking_locate(bytes.data(), bytes.size(), game, &out);
        CHECK(why && std::strstr(why, expected));
        if (!why || !std::strstr(why, expected)) std::printf("AI Cooking fixture: expected [%s], got [%s]\n", expected, why ? why : "located");
        Patchable copy(bytes);
        const std::vector<uint8_t> pristine = copy.memory;
        CHECK(!ai_cooking_install(copy.memory.data(), copy.size, 0, game, 0, nullptr, why, copy.stubs(), 0x10000));
        CHECK(copy.memory == pristine && !ai_cooking_available());
    };
    const uint32_t manager = sites.sites[AI_COOK_SITE_MANAGER_FRAME];
    std::vector<uint8_t> bytes = image;
    bytes[sites.sites[AI_COOK_SITE_PLATE_CLICK]] ^= 0xff;
    refuse(bytes, "plate click handler site was not found");
    bytes = image;
    bytes.insert(bytes.end(), image.begin() + manager - 0x20, image.begin() + manager + 0x40);
    refuse(bytes, "found more than once");
    refuse(std::vector<uint8_t>(image.begin(), image.begin() + sites.sites[AI_COOK_SITE_STATION_CLICK]), "was not found");
    bytes = image;
    bytes[manager + 0x1fb] ^= 0x04;  // mov rdi,r13 becomes mov rdi,rbp: same length, other code
    refuse(bytes, "camp code differs from the verified code");
    bytes = image;
    bytes[CallTarget(image, sites.sites[AI_COOK_SITE_HUMAN_TOUCH_A])] ^= 0xff;
    refuse(bytes, "does not reach the local-human test");
    bytes = image;
    bytes[CallTarget(image, sites.sites[AI_COOK_SITE_CONFIRM_PAD])] ^= 0xff;
    refuse(bytes, "does not reach the seat's pad lookup");
    bytes = image;
    bytes[CallTarget(image, manager - 0x11d1)] ^= 0xff;
    refuse(bytes, "camp timer getter differs");
    bytes = image;
    bytes.resize((bytes.size() + 3) & ~size_t(3));
    bytes.insert(bytes.end(), image.begin() + sites.food_table, image.begin() + sites.food_table + 40 * 0x54);
    refuse(bytes, "food table was not found exactly once");
    AiCookSites out;
    CHECK(ai_cooking_locate(image.data(), image.size(), "CUSA99999-1.00", &out) != nullptr);

    // Another patch took the last site after the sites were located: the install refuses before any site is written.
    Patchable copy(image);
    copy.memory[sites.sites[AI_COOK_SITE_PLATE_CLICK]] = 0xe9;
    const std::vector<uint8_t> expected = copy.memory;
    CHECK(!ai_cooking_install(copy.memory.data(), copy.size, 0, game, 0, &sites, nullptr, copy.stubs(), 0x10000));
    CHECK(copy.memory == expected && !ai_cooking_available());
    // Two sites that would overlap are refused as a whole.
    AiCookSites overlapping = sites;
    overlapping.sites[AI_COOK_SITE_GET_PAD] = manager + 2;
    std::memcpy(overlapping.originals[AI_COOK_SITE_GET_PAD], image.data() + manager + 2, 6);
    Patchable other(image);
    const std::vector<uint8_t> untouched = other.memory;
    CHECK(!ai_cooking_install(other.memory.data(), other.size, 0, game, 0, &overlapping, nullptr, other.stubs(), 0x10000));
    CHECK(other.memory == untouched && !ai_cooking_available());
    return true;
}

// Locates, verifies and installs on one image; the searched path must find the very sites the pinned table has.
bool ImageHooks(const std::vector<uint8_t>& image, const char* game, const char* label, AiCookSites* sites) {
    if (!LocateAndInstall(image, game, label, sites)) return false;
    AiCookSites searched;
    for (const char* key : {"CUSA10209-1.02", "CUSA10487-1.03"})
        CHECK(ai_cooking_locate(image.data(), image.size(), key, &searched) == nullptr &&
              std::memcmp(searched.sites, sites->sites, sizeof(sites->sites)) == 0 && searched.food_table == sites->food_table);
    return true;
}

// The locator on every local game image (the boot images the loader reads and the research images, image offsets as
// addresses); each build's sites where its executable has them, and a build's pinned sites refuse another build's image.
// Asia/Hong Kong 1.02 and Europe 1.03 have no local executable: their searched path runs on relocated copies of a real
// image, which is synthetic evidence only.
void SiteTests() {
    for (int i = 0; i < 8; ++i) g_rows[i] = BuildRow{kAllBuilds[i]};
    LocatorRefusalTests();
    std::vector<uint8_t> image;
    const fs::path local = fs::path(DCP_SOURCE_DIR) / "build" / "image" / "v1.03" / "boot.bin";
    AiCookSites sites;
    if (fs::exists(local) && ReadBootImage(local, &image)) {
        BuildRow& row = Row("CUSA10454-1.00");
        row.hooks = Combine(row.hooks, Section(row, [&] {
            const bool ok = LocateAndInstall(image, "CUSA10454-1.00", "US 1.00 boot image", &sites);
            for (int i = AI_COOK_SITE_HUMAN_TOUCH_A; ok && i <= AI_COOK_SITE_CONFIRM_PAD; ++i)
                CHECK(CallTarget(image, sites.sites[i]) == (i == AI_COOK_SITE_CONFIRM_PAD ? 0x271c0u : 0x271a0u));
            for (const Evidence& e : kEvidence) CHECK(std::memcmp(image.data() + e.offset, e.bytes.data(), e.bytes.size()) == 0);
            FoodTableTest(image);
            return ok;
        }));
        std::puts("AI Cooking: local US 1.00 boot image located, installed and verified");
    } else {
        std::puts("AI Cooking: no local US 1.00 boot image; its real-executable checks SKIPPED");
    }
    const fs::path research = fs::path(DCP_SOURCE_DIR) / "build" / "research" / "image" / "CUSA10454-1.01" / "boot.bin";
    std::vector<uint8_t> update;
    if (fs::exists(research) && ReadBootImage(research, &update)) {
        BuildRow& row = Row("CUSA10454-1.01");
        row.hooks = Combine(row.hooks, Section(row, [&] {
            const bool ok = LocateAndInstall(update, "CUSA10454-1.01", "US 1.01 boot image", &sites);
            if (update.size() == image.size())
                for (const Evidence& e : kEvidence) CHECK(std::memcmp(update.data() + e.offset, e.bytes.data(), e.bytes.size()) == 0);
            return ok;
        }));
        std::puts("AI Cooking: local US 1.01 boot image located, installed and verified");
    } else {
        std::puts("AI Cooking: no local US 1.01 boot image; its real-executable checks SKIPPED");
    }
    const fs::path folder = fs::path(DCP_SOURCE_DIR) / "build" / "research" / "archaeology" / "img";
    const struct {
        const char* file;
        const char* game;
    } research_images[] = {{"us100.img", "CUSA10454-1.00"}, {"ru101.img", "CUSA10454-1.01"}, {"jp100.img", "CUSA07001-1.00"},
                           {"jp102.img", "CUSA07001-1.02"}, {"jp103.img", "CUSA07001-1.03"}, {"hk100.img", "CUSA10209-1.00"}};
    std::map<std::string, AiCookSites> located;
    std::vector<uint8_t> us100, hk100;
    for (const auto& r : research_images) {
        const std::vector<uint8_t> bytes = ReadFile(folder / r.file);
        BuildRow& row = Row(r.game);
        if (bytes.empty()) {
            row.signatures = std::string(r.file) + " missing";
            continue;
        }
        row.evidence = "real executable";
        AiCookSites found;
        const int hooks = Section(row, [&] { return ImageHooks(bytes, r.game, r.file, &found); });
        row.hooks = Combine(row.hooks, hooks);
        const char* why = ai_cooking_locate(bytes.data(), bytes.size(), r.game, &found);
        row.signatures = why ? why : "12/12 sites found once, 4 region digests match";
        row.recipes = Section(row, [&] { return RecipeChecks(bytes); });
        if (!why) located[r.game] = found;
        if (!std::strcmp(r.file, "us100.img")) us100 = bytes, row.hooks = Combine(row.hooks, Section(row, [&] { return LocatorFailureFixtures(bytes, r.game, found); }));
        if (!std::strcmp(r.file, "hk100.img")) hk100 = bytes;
        std::printf("LOCAL-IMAGE|%s|%s|camp manager 0x%x, food table 0x%x\n", r.file, r.game, found.sites[0], found.food_table);
    }
    // A build's pinned sites refuse every image whose sites differ.
    for (const auto& [game, own] : located)
        for (const auto& r : research_images) {
            const auto other = located.find(r.game);
            if (other == located.end() || !std::memcmp(other->second.sites, own.sites, sizeof(own.sites))) continue;
            const std::vector<uint8_t> bytes = ReadFile(folder / r.file);
            AiCookSites out;
            const char* why = ai_cooking_locate(bytes.data(), bytes.size(), game.c_str(), &out);
            CHECK(why && std::strstr(why, "not where"));
        }
    const struct {
        const char* game;
        const std::vector<uint8_t>* source;
        const char* source_game;
        size_t shift;
        const char* evidence;
    } synthetic[] = {{"CUSA10209-1.02", &hk100, "CUSA10209-1.00", 0x40, "synthetic fixture (hk100 relocated)"},
                     {"CUSA10487-1.03", &us100, "CUSA10454-1.00", 0x10, "synthetic fixture (us100 relocated)"}};
    for (const auto& s : synthetic) {
        BuildRow& row = Row(s.game);
        if (s.source->empty() || !located.count(s.source_game)) {
            row.signatures = "searched at startup; no source image for the fixture";
            continue;
        }
        row.evidence = s.evidence;
        const std::vector<uint8_t> moved = Shifted(*s.source, s.shift);
        const AiCookSites& base = located[s.source_game];
        row.hooks = Section(row, [&] {
            AiCookSites found;
            const bool ok = ImageHooks(moved, s.game, s.evidence, &found);
            for (int i = 0; ok && i < AI_COOK_SITE_COUNT; ++i) CHECK(found.sites[i] == base.sites[i] + s.shift);
            CHECK(!ok || found.food_table == base.food_table + s.shift);
            AiCookSites pinned;
            const char* why = ai_cooking_locate(moved.data(), moved.size(), s.source_game, &pinned);
            CHECK(why && std::strstr(why, "not where"));
            return ok;
        });
        row.signatures = "no pinned sites: searched at startup; 12/12 found once on the fixture";
        row.recipes = Section(row, [&] { return RecipeChecks(moved); });
    }
    if (located.empty()) std::puts("NO_EXECUTABLE: the AI Cooking locator was not run on the research images");
    for (BuildRow& row : g_rows) row.camp = Combine(Section(row, [&] { return NativeLifecycleTest(row.game); }), g_sessions);
}

const char* Verdict(int result) { return result < 0 ? "NOT RUN" : result ? "PASS" : "FAIL"; }

void PrintMatrix() {
    if (g_require_images)
        for (const BuildRow& row : g_rows) CHECK(row.hooks == 1 && row.recipes == 1 && row.camp == 1);
    std::puts("AI-COOKING-MATRIX|build|hooks|recipe tables|simulated camp|evidence|signatures|checks|failures");
    for (const BuildRow& row : g_rows)
        std::printf("AI-COOKING-MATRIX|%s|%s|%s|%s|%s|%s|%d|%d\n", row.game, Verdict(row.hooks), Verdict(row.recipes),
                    Verdict(row.camp), row.evidence, row.signatures.c_str(), row.checks, row.failures);
}

// A camp laid out in host memory with the US 1.00 offsets, driven through the real hook handlers.
struct NativeCamp {
    std::vector<uint8_t> manager = std::vector<uint8_t>(0xc00), owner = std::vector<uint8_t>(0x4420),
                         units = std::vector<uint8_t>(0x420), game = std::vector<uint8_t>(0x200),
                         party = std::vector<uint8_t>(0xa8 + 4 * 0x23b0), ui = std::vector<uint8_t>(0x800),
                         timer = std::vector<uint8_t>(0x700), pads = std::vector<uint8_t>(4 * 0x920),
                         entries = std::vector<uint8_t>(2 * 0x20);
    std::vector<uint8_t> cursors[4], controllers[4], objects[2];

    template <typename T>
    static void Put(std::vector<uint8_t>& v, size_t at, T value) {
        if (at + sizeof(value) > v.size()) std::abort();
        std::memcpy(v.data() + at, &value, sizeof(value));
    }
    static uint64_t Address(std::vector<uint8_t>& v) { return reinterpret_cast<uintptr_t>(v.data()); }
    uint64_t Record(int seat) { return Address(party) + 0xa8 + uint64_t(seat) * 0x23b0; }

    NativeCamp() {
        Put(manager, 0x1e0, Address(owner));
        Put<uint8_t>(manager, 0x5b, 0xaa);
        Put(owner, 0x998, Address(units));
        Put<int32_t>(owner, 0x4418, 2);
        Put(units, 0x20, Address(game));
        Put(game, 0x80, Address(party));
        Put(game, 0xa8, Address(ui));
        Put(game, 0x110, Address(pads));
        Put(ui, 0x738, Address(timer));
        Put<int32_t>(timer, 0x610, 5000);
        for (int seat = 0; seat < 4; ++seat) {
            const size_t record = 0xa8 + size_t(seat) * 0x23b0;
            Put<int32_t>(party, record + 0x21e0, 0);
            Put<int32_t>(party, record + 0x21e4, seat ? 1 : 0);
            Put<uint8_t>(party, record + 0x27, uint8_t(seat + 1));
            Put<uint8_t>(party, record + 0x21dc, seat ? 0xff : 0);
            Put<int16_t>(manager, 0xae0 + size_t(seat) * 2, -1);
            cursors[seat].assign(0x3920, 0);
            controllers[seat].assign(0xb28, 0);
            Put(cursors[seat], 0x9b8, Address(controllers[seat]));
            Put(units, 0x1a0 + size_t(seat) * 0x20, Address(cursors[seat]));
        }
        // The player's pad: action 0x2a on raw button 6 and device-driven through a source, action 1 on raw 6 and 7.
        Put<int32_t>(pads, 0xa0 + 0x2a * 0x30, 6);
        Put<uint8_t>(pads, 0xa0 + 0x2a * 0x30 + 0x15, 1);
        Put<uint64_t>(pads, 0xa0 + 0x2a * 0x30 + 0x28, 0x1234);
        Put<int32_t>(pads, 0xa0 + 1 * 0x30, 6);
        Put<int32_t>(pads, 0xa0 + 1 * 0x30 + 4, 7);
        Put<uint8_t>(pads, 0xa0 + 1 * 0x30 + 0x15, 2);
        Put<uint8_t>(pads, 0x28 + 6 * 5, 1);
        const int subtypes[2] = {8, 0x10};
        for (int i = 0; i < 2; ++i) {
            objects[i].assign(0x4cc0, 0);
            Put<int32_t>(objects[i], 0x2980, 2);
            Put<int32_t>(objects[i], 0x7b8, subtypes[i]);
            Put<float>(objects[i], 0x3f0, i ? 120.0f : 0.0f);
            Put<float>(objects[i], 0x3f4, i ? 40.0f : 0.0f);
            Put<uint16_t>(objects[i], 0x38c0, 0xffff);
            Put<int8_t>(objects[i], 0x38c2, -1);
            Put<int32_t>(objects[i], 0x4cb0, -1);
            Put<uint16_t>(objects[i], 0x3bb8, 0xffff);
            Put<uint8_t>(objects[i], 0x103, i ? 9 : 0xa4);
            Put<uint64_t>(objects[i], 0x29c4, i ? 120 : 0);
            Put(entries, size_t(i) * 0x20 + 8, Address(objects[i]));
        }
        Put(units, 0xa0, Address(entries));
        Put(units, 0xa8, Address(entries) + entries.size());
    }

    void Frame() {
        GuestRegs regs = {};
        regs.rdi = Address(manager);
        ai_cooking_run_handler_for_tests(AI_COOK_SITE_MANAGER_FRAME, &regs);
    }
    GuestRegs Call(int site, uint64_t rdi, uint64_t rsi = 0, uint64_t rax = 0, uint64_t rcx = 0) {
        GuestRegs regs = {};
        regs.rdi = rdi;
        regs.rsi = rsi;
        regs.rax = rax;
        regs.rcx = rcx;
        ai_cooking_run_handler_for_tests(site, &regs);
        return regs;
    }
};

// The gate that stopped every companion in the game: phase 0 is the cooking phase and state 0xaa is normal.
void NativeGateTest() {
    CHECK(ai_cooking_select_build_for_tests("CUSA10454-1.00"));
    NativeCamp camp;
    AiCookWorld world;
    CHECK(ai_cooking_read_camp_for_tests(NativeCamp::Address(camp.manager), &world));
    CHECK(world.playing && world.gate == nullptr && world.frames_left == 5000 && world.camp == 2);
    CHECK(world.object_count == 2 && world.objects[1].group == AI_COOK_FOOD && world.objects[1].item == 120);
    CHECK(world.seats[0].kind == AI_COOK_SEAT_HUMAN && world.seats[1].kind == AI_COOK_SEAT_AI && world.seats[1].has_cursor);
    struct Case {
        size_t at;
        std::vector<uint8_t>* object;
        std::vector<uint8_t> bytes;
    };
    const Case closed[] = {{0x5c, &camp.manager, {3}},
                           {0x5c, &camp.manager, {1}},
                           {0x614, &camp.timer, {1}},
                           {0x610, &camp.timer, {0, 0, 0, 0}},
                           {0x238, &camp.ui, {1, 0, 0, 0, 0, 0, 0, 0}}};
    for (const Case& c : closed) {
        std::vector<uint8_t> saved(c.object->begin() + c.at, c.object->begin() + c.at + c.bytes.size());
        std::memcpy(c.object->data() + c.at, c.bytes.data(), c.bytes.size());
        CHECK(ai_cooking_read_camp_for_tests(NativeCamp::Address(camp.manager), &world));
        CHECK(!world.playing && world.gate != nullptr);
        std::memcpy(c.object->data() + c.at, saved.data(), saved.size());
    }
}

// Hover is the manager's word per seat; the held object is the cursor's +0x3910 at object +0x3e8 while it is carried;
// the touch point folds z and the hit offset in.
void NativeLayoutTest() {
    CHECK(ai_cooking_select_build_for_tests("CUSA10454-1.00"));
    NativeCamp camp;
    NativeCamp::Put<float>(camp.objects[1], 0x3f8, 15.0f);
    NativeCamp::Put<float>(camp.objects[1], 0x2c00, 4.0f);
    NativeCamp::Put<float>(camp.objects[1], 0x2c08, -5.0f);
    NativeCamp::Put<int16_t>(camp.manager, 0xae0 + 2, 131);
    const uint64_t food = NativeCamp::Address(camp.objects[1]);
    NativeCamp::Put(camp.cursors[1], 0x3910, food + 0x3e8);
    NativeCamp::Put(camp.cursors[2], 0x3910, food + 0x430);
    AiCookWorld world;
    CHECK(ai_cooking_read_camp_for_tests(NativeCamp::Address(camp.manager), &world));
    const AiCookObject& f = world.objects[1];
    CHECK(f.touch_x == 124.0f && f.touch_y == 50.0f && f.positioned);
    CHECK(world.objects[0].group == AI_COOK_COOKWARE && !world.objects[0].positioned);
    CHECK(world.seats[1].hover_unit == 131 && world.seats[0].hover_unit == -1);
    CHECK(world.seats[1].held == 0);
    NativeCamp::Put<uint8_t>(camp.objects[1], 0x103, 0);
    CHECK(ai_cooking_read_camp_for_tests(NativeCamp::Address(camp.manager), &world));
    CHECK(world.seats[1].held == food && world.seats[2].held == 0);
    ai_cooking_select_build_for_tests(nullptr);
}

// The virtual pad: every device source cleared, action 0x2a alone on a raw button no other action uses.
void NativeInputTest() {
    CHECK(ai_cooking_select_build_for_tests("CUSA10454-1.00"));
    ai_cooking_set_enabled(1);
    ai_cooking_set_event_sink(Sink);
    NativeCamp camp;
    {
        Quiet quiet;
        camp.Frame();
    }
    const uint64_t ai_controller = NativeCamp::Address(camp.controllers[1]);
    GuestRegs pad = camp.Call(AI_COOK_SITE_GET_PAD, ai_controller);
    CHECK(pad.skip && pad.rax != 0 && pad.rax != NativeCamp::Address(camp.pads));
    CHECK(!camp.Call(AI_COOK_SITE_GET_PAD, NativeCamp::Address(camp.controllers[0])).skip);
    const uint8_t* vpad = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(pad.rax));
    const int confirm = ai_cooking_confirm_button_for_tests();
    CHECK(confirm >= 0 && confirm < 0x18 && confirm != 6 && confirm != 7);
    int32_t raw;
    std::memcpy(&raw, vpad + 0xa0 + 0x2a * 0x30, 4);
    CHECK(raw == confirm && vpad[0xa0 + 0x2a * 0x30 + 0x15] == 1 && vpad[0xa0 + 0x2a * 0x30 + 0x14] == 0);
    for (int action = 0; action < 0x2b; ++action) {
        uint64_t source;
        std::memcpy(&source, vpad + 0xa0 + size_t(action) * 0x30 + 0x28, 8);
        CHECK(source == 0);
    }
    for (int button = 0; button < 0x18; ++button) CHECK(vpad[0x28 + button * 5] == 0);
    CHECK(camp.Call(AI_COOK_SITE_PAD_AXIS, pad.rax, 4).skip);
    CHECK(!camp.Call(AI_COOK_SITE_PAD_AXIS, NativeCamp::Address(camp.pads), 4).skip);
    static const uint32_t kMask = 1;
    const uint64_t mask = reinterpret_cast<uintptr_t>(&kMask);
    GuestRegs gate = camp.Call(AI_COOK_SITE_CURSOR_GATE, 0, 0, camp.Record(1), mask);
    CHECK(gate.rcx != mask && *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(gate.rcx)) == 0);
    CHECK(camp.Call(AI_COOK_SITE_CURSOR_GATE, 0, 0, camp.Record(0), mask).rcx == mask);
    CHECK(camp.Call(AI_COOK_SITE_TOUCH_GATE, 0, 0, mask, camp.Record(2)).rax != mask);
    GuestRegs human = camp.Call(AI_COOK_SITE_HUMAN_TOUCH_A, camp.Record(3));
    CHECK(human.skip && human.rax == 1);
    CHECK(!camp.Call(AI_COOK_SITE_HUMAN_CONFIRM, camp.Record(0)).skip);
    GuestRegs confirm_pad = camp.Call(AI_COOK_SITE_CONFIRM_PAD, camp.Record(1));
    CHECK(confirm_pad.skip && confirm_pad.rax == pad.rax);
    NativeCamp::Put<uint8_t>(camp.manager, 0x5c, 1);
    {
        Quiet quiet;
        camp.Frame();
    }
    CHECK(!camp.Call(AI_COOK_SITE_GET_PAD, ai_controller).skip);
    NativeCamp::Put<uint8_t>(camp.manager, 0x5c, 0);
    ai_cooking_set_enabled(0);
    {
        Quiet quiet;
        for (int frame = 0; frame < 30; ++frame) camp.Frame();
    }
    CHECK(!camp.Call(AI_COOK_SITE_GET_PAD, ai_controller).skip);
    ai_cooking_select_build_for_tests(nullptr);
}

GuestRegs Pattern(uint64_t rdi, uint64_t rsi = 0, uint64_t rax = 0, uint64_t rcx = 0) {
    GuestRegs regs;
    std::memset(&regs, 0x5a, sizeof(regs));
    regs.skip = 0;
    regs.rdi = rdi, regs.rsi = rsi, regs.rax = rax, regs.rcx = rcx;
    return regs;
}

// The 8-byte words of the saved registers a handler changed, as offsets into GuestRegs; the stub reloads all of them.
std::set<size_t> Changed(int site, GuestRegs regs) {
    const GuestRegs before = regs;
    ai_cooking_run_handler_for_tests(site, &regs);
    std::set<size_t> changed;
    const auto* a = reinterpret_cast<const uint8_t*>(&before);
    const auto* b = reinterpret_cast<const uint8_t*>(&regs);
    for (size_t at = 0; at < sizeof(GuestRegs); at += 8)
        if (std::memcmp(a + at, b + at, 8)) changed.insert(at);
    return changed;
}

int g_assists = 0, g_timer_assists = 0;
void CountAssist() { ++g_assists; }
void CountTimerAssist() { ++g_timer_assists; }

// One build's camp through the real hook handlers: entry, a distinct cook per companion, register use, a remote player,
// the setting, assistance, the end of the camp and the next camp.
bool NativeLifecycleTest(const char* game) {
    const int failures = g_failures;
    CHECK(ai_cooking_select_build_for_tests(game));
    ai_cooking_set_enabled(1);
    ai_cooking_set_event_sink(Sink);
    cooking_assist_wire(CountAssist, CountTimerAssist);
    g_events.clear();
    g_assists = g_timer_assists = 0;
    NativeCamp camp;
    int timer = 5000;
    auto frames = [&](int count) {
        Quiet quiet;
        for (int frame = 0; frame < count; ++frame) {
            timer = timer > 0 ? timer - 1 : 0;
            NativeCamp::Put<int32_t>(camp.timer, 0x610, timer);
            camp.Frame();
        }
    };
    frames(10);
    CHECK(Count("FLOW_ASSIGNED") == 3 && ai_cooking_driven_mask() == 0xe);
    std::set<int> cooks;
    int gourmets = 0;
    for (int seat = 1; seat < 4; ++seat) {
        const int profile = ai_cooking_summary(seat)->profile;
        cooks.insert(profile);
        gourmets += profile == AI_COOK_GOURMET_PROFILE;
    }
    CHECK(cooks.size() == 3 && gourmets == 1 && ai_cooking_summary(0)->profile == -1);

    const uint64_t human = NativeCamp::Address(camp.controllers[0]), cpu = NativeCamp::Address(camp.controllers[1]);
    static const uint32_t kMask = 1;
    const uint64_t mask = reinterpret_cast<uintptr_t>(&kMask);
    const std::set<size_t> none, rax_skip = {offsetof(GuestRegs, rax), offsetof(GuestRegs, skip)};
    CHECK(Changed(AI_COOK_SITE_MANAGER_FRAME, Pattern(0)) == none);
    CHECK(Changed(AI_COOK_SITE_GET_PAD, Pattern(human)) == none);
    CHECK(Changed(AI_COOK_SITE_PAD_AXIS, Pattern(NativeCamp::Address(camp.pads), 4)) == none);
    CHECK(Changed(AI_COOK_SITE_CURSOR_GATE, Pattern(0, 0, camp.Record(0), mask)) == none);
    CHECK(Changed(AI_COOK_SITE_TOUCH_GATE, Pattern(0, 0, mask, camp.Record(0))) == none);
    for (int site = AI_COOK_SITE_HUMAN_TOUCH_A; site <= AI_COOK_SITE_CONFIRM_PAD; ++site) CHECK(Changed(site, Pattern(camp.Record(0))) == none);
    CHECK(Changed(AI_COOK_SITE_STATION_CLICK, Pattern(NativeCamp::Address(camp.objects[1]), 1)) == none);
    CHECK(Changed(AI_COOK_SITE_PLATE_CLICK, Pattern(NativeCamp::Address(camp.objects[1]), 1)) == none);
    GuestRegs pad = Pattern(cpu);
    ai_cooking_run_handler_for_tests(AI_COOK_SITE_GET_PAD, &pad);
    CHECK(Changed(AI_COOK_SITE_GET_PAD, Pattern(cpu)) == rax_skip);
    CHECK(Changed(AI_COOK_SITE_PAD_AXIS, Pattern(pad.rax, 4)) == (std::set<size_t>{0, 8, offsetof(GuestRegs, skip)}));
    CHECK(Changed(AI_COOK_SITE_CURSOR_GATE, Pattern(0, 0, camp.Record(1), mask)) == std::set<size_t>{offsetof(GuestRegs, rcx)});
    CHECK(Changed(AI_COOK_SITE_TOUCH_GATE, Pattern(0, 0, mask, camp.Record(2))) == std::set<size_t>{offsetof(GuestRegs, rax)});
    for (int site = AI_COOK_SITE_HUMAN_TOUCH_A; site <= AI_COOK_SITE_CONFIRM_PAD; ++site)
        CHECK(Changed(site, Pattern(camp.Record(3))) == rax_skip);

    // A remote player seated (Online Play): the companions are left to the game until the seat is local again.
    const size_t remote_kind = 0xa8 + 2 * 0x23b0 + 0x21e0;
    NativeCamp::Put<int32_t>(camp.party, remote_kind, 1);
    frames(5);
    CHECK(ai_cooking_driven_mask() == 0 && Changed(AI_COOK_SITE_GET_PAD, Pattern(cpu)) == none);
    NativeCamp::Put<int32_t>(camp.party, remote_kind, 0);
    frames(5);
    CHECK(ai_cooking_driven_mask() == 0xe);
    ai_cooking_set_enabled(0);
    frames(5);
    CHECK(ai_cooking_driven_mask() == 0 && Changed(AI_COOK_SITE_GET_PAD, Pattern(cpu)) == none);
    ai_cooking_set_enabled(1);
    frames(5);
    CHECK(ai_cooking_driven_mask() == 0xe);

    // Assistance: a companion's served dish is reported once per camp, which keeps the session off the boards.
    CHECK(g_assists == 0 && !ai_cooking_served_any());
    {
        SetFoodTable();
        Model model(1);
        const AiCookCamp served = Camp(7);
        Quiet quiet;
        ai_cooking_begin(&served, &model.w);
        for (int frame = 0; frame < 6000 && !ai_cooking_served_any(); ++frame) model.Step();
    }
    CHECK(ai_cooking_served_any());
    frames(3);
    CHECK(g_assists == 1);

    // The end of the camp: one completion report, nothing driven.
    const int reports = Count("CAMP_REPORT");
    NativeCamp::Put<uint8_t>(camp.manager, 0x5c, 1);
    timer = 0;
    frames(3);
    CHECK(Count("CAMP_REPORT") == reports + 1 && ai_cooking_driven_mask() == 0 && g_assists == 1);
    CHECK(Changed(AI_COOK_SITE_GET_PAD, Pattern(cpu)) == none);

    // The next camp starts clean.
    const int flows = Count("FLOW_ASSIGNED");
    NativeCamp::Put<uint8_t>(camp.manager, 0x5c, 0);
    timer = 5000;
    frames(5);
    CHECK(Count("FLOW_ASSIGNED") == flows + 3 && !ai_cooking_served_any() && ai_cooking_driven_mask() == 0xe && g_assists == 1);
    for (int seat = 1; seat < 4; ++seat) CHECK(ai_cooking_summary(seat)->picked == 0 && ai_cooking_summary(seat)->served == 0);

    CHECK(g_assists == 1 && g_timer_assists == 0);
    ai_cooking_set_enabled(0);
    frames(2);
    cooking_assist_wire(nullptr, nullptr);
    ai_cooking_select_build_for_tests(nullptr);
    return g_failures == failures;
}

// ---- Recipe knowledge, scoring and the Gourmet Cook ------------------------------------------------------------------

std::map<int, std::string> LoadItemNames(const fs::path& sheet) {
    std::map<int, std::string> names;
    std::ifstream in(sheet, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    size_t at = 0;
    while ((at = text.find("\"index\":", at)) != std::string::npos) {
        const int index = std::atoi(text.c_str() + at + 8);
        const size_t en = text.find("\"en\":", at);
        if (en == std::string::npos) break;
        const size_t open = text.find('"', en + 5);
        std::string name;
        for (size_t i = open + 1; i < text.size() && text[i] != '"'; ++i) {
            if (text[i] == '\\' && i + 1 < text.size()) {
                if (text[i + 1] == 'u' && i + 5 < text.size()) {
                    const long cp = std::strtol(text.substr(i + 2, 4).c_str(), nullptr, 16);
                    name += cp < 128 ? char(cp) : cp == 0xe8 ? 'e' : '?';
                    i += 5;
                } else {
                    name += text[i + 1];
                    ++i;
                }
            } else if (static_cast<unsigned char>(text[i]) == 0xc3 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xa8) {
                name += 'e';
                ++i;
            } else {
                name += text[i];
            }
        }
        while (!name.empty() && name.back() == ' ') name.pop_back();
        names[index] = name;
        at = open + 1;
    }
    return names;
}

// The recipe metadata against the game's own tables and the English item sheet.
void RecipeTableTest(const std::vector<uint8_t>& image) {
    AiCookFood table[64];
    int first = 0;
    const uint64_t at = ai_cooking_find_food_table(image.data(), image.size());
    CHECK(ai_cooking_read_food_table(image.data(), image.size(), at, table, 64, &first) == 40 && first == 113);
    const std::map<int, std::string> names = LoadItemNames(fs::path(DCP_SOURCE_DIR) / "localization" / "en" / "sheets" / "ItemList.json");
    const bool have_names = names.count(151) != 0;
    if (!have_names) std::puts("AI Cooking: no English ItemList sheet; name checks SKIPPED");
    struct Camp {
        uint32_t offset;
        int count;
    };
    // The camp ingredient lists follow the food table (US 1.00: 0xbdb1f0, 0xbdb580, 0xbdb890).
    const Camp camps[3] = {{uint32_t(at) + 0xd20, 15}, {uint32_t(at) + 0x10b0, 13}, {uint32_t(at) + 0x13c0, 17}};
    unsigned mask[AI_COOK_INGREDIENT_COUNT] = {};
    unsigned seasoning_mask[AI_COOK_SEASONING_TYPES] = {};
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < camps[c].count; ++i) {
            int32_t item;
            if (!at || camps[c].offset + size_t(i) * 0x3c + 4 > image.size()) continue;
            std::memcpy(&item, image.data() + camps[c].offset + size_t(i) * 0x3c, sizeof(item));
            const bool known = ai_cooking_is_seasoning(item) || ai_cook_ingredient(item);
            CHECK(known);
            if (!known) continue;
            if (item >= AI_COOK_FIRST_INGREDIENT) mask[item - AI_COOK_FIRST_INGREDIENT] |= 1u << c;
            else seasoning_mask[item - AI_COOK_FIRST_SEASONING] |= 1u << c;
        }
    for (int item = AI_COOK_FIRST_INGREDIENT; item < AI_COOK_FIRST_INGREDIENT + AI_COOK_INGREDIENT_COUNT; ++item) {
        const AiCookIngredient* ing = ai_cook_ingredient(item);
        CHECK(ing && ing->item == item && ing->camps == mask[item - AI_COOK_FIRST_INGREDIENT]);
        if (!ing) continue;
        const AiCookFood& food = table[item - 113];
        for (int v = 0; v < 2; ++v)
            for (int k = 0; k < 4; ++k) CHECK(food.bonus[v][k] > 0 && food.bonus[v][k] % 100 == 0);
        for (float m : food.seasoning) CHECK(m >= 1.1f && m <= 1.4f);
        CHECK(!std::strcmp(ai_cook_dish_name(item, 0), ing->pan_dish) && !std::strcmp(ai_cook_dish_name(item, 1), ing->pot_dish));
        if (!have_names) continue;
        CHECK(names.at(item) == ing->name);
        if (names.at(item + 547) != ing->pan_dish || names.at(item + 587) != ing->pot_dish)
            std::printf("names of item %d: [%s] [%s]\n", item, names.at(item + 547).c_str(), names.at(item + 587).c_str());
        CHECK(names.at(item + 547) == ing->pan_dish && names.at(item + 587) == ing->pot_dish);
    }
    for (int type = 0; type < AI_COOK_SEASONING_TYPES; ++type) {
        for (int c = 0; c < 3; ++c)
            CHECK((ai_cook_absent_reason(AI_COOK_FIRST_SEASONING + type, c) == AI_COOK_NOT_AVAILABLE_IN_THIS_CAMP) == !(seasoning_mask[type] >> c & 1u));
        if (have_names) CHECK(names.at(AI_COOK_FIRST_SEASONING + type) == ai_cook_seasoning_name(AI_COOK_FIRST_SEASONING + type));
    }
    // Red Dragon: the values the game stores for both cookware kinds, and the quality multipliers of its five seasonings.
    const AiCookFood& dragon = table[151 - 113];
    CHECK(dragon.value == 15000 && dragon.bonus[0][0] == 3400 && dragon.bonus[0][1] == 1800 && dragon.bonus[0][2] == 1000 && dragon.bonus[0][3] == 1500);
    CHECK(dragon.bonus[1][1] == 1000 && dragon.bonus[1][2] == 1800);
    CHECK(dragon.seasoning[3] == 1.4f && dragon.seasoning[1] == 1.1f);
    CHECK(ai_cook_boss_gate(151) && ai_cook_boss_gate(151)->round == 6 && ai_cook_boss_gate(151)->route == 2 && !ai_cook_boss_gate(152));
}

void RecipeFormulaTest(const std::vector<uint8_t>& image) {
    AiCookFood table[64];
    int first = 0;
    ai_cooking_read_food_table(image.data(), image.size(), ai_cooking_find_food_table(image.data(), image.size()), table, 64, &first);
    const AiCookFood& dragon = table[151 - 113];
    // The game's level multipliers: capture 693 stored 0.3 for every dish lifted at level 4 and scored 4500 * 0.3 = 1350.
    CHECK(ai_cook_level_quality(3) == 1.0f && ai_cook_level_quality(4) == 0.3f && ai_cook_level_quality(2) == 0.6f && ai_cook_level_quality(1) == 0.2f);
    CHECK(ai_cook_quality(&dragon, 3, 0) == 1.0f);
    CHECK(std::fabs(ai_cook_quality(&dragon, 3, 1u << 3) - 1.4f) < 1e-5f);
    CHECK(ai_cook_quality(&dragon, 3, 1u << 3) == ai_cook_quality(&dragon, 3, (1u << 3) | (1u << 3)));
    CHECK(ai_cook_quality(&dragon, 3, 0x1f) > ai_cook_quality(&dragon, 3, 0x7) && ai_cook_quality(&dragon, 4, 0x1f) < 1.0f);
    int bonus[4];
    ai_cook_dish_bonuses(&dragon, 0, 1.0f, bonus);
    CHECK(bonus[0] == 34 && bonus[1] == 18 && bonus[2] == 10 && bonus[3] == 15);
    ai_cook_dish_bonuses(&dragon, 1, 1.0f, bonus);
    CHECK(bonus[1] == 10 && bonus[2] == 18);
    ai_cook_dish_bonuses(&dragon, 0, 0.3f, bonus);
    CHECK(bonus[0] == 10 && bonus[1] == 5 && bonus[2] == 3 && bonus[3] == 4);
    CHECK(int(4500 * ai_cook_level_quality(4)) == 1350);
    CHECK(ai_cook_cookware_variant(0) == 0 && ai_cook_cookware_variant(1) == 1 && ai_cook_cookware_variant(2) == 1 && ai_cook_cookware_variant(3) == 0);
    CHECK(!std::strcmp(ai_cook_dish_name(151, 0), "Red Dragon Steak") && !std::strcmp(ai_cook_dish_name(151, 1), "Red Dragon Stew"));
    int order[5];
    CHECK(ai_cook_seasoning_order(&dragon, 0x1d, order) == 4 && order[0] == 3);
    // The same Kraken is Attack in the pot and Defense in the pan.
    const AiCookFood& kraken = table[129 - 113];
    int pan[4], pot[4];
    ai_cook_dish_bonuses(&kraken, 0, 1.0f, pan);
    ai_cook_dish_bonuses(&kraken, 1, 1.0f, pot);
    CHECK(pan[2] > pan[1] && pot[1] > pot[2]);
}

AiCookRecipeResult Score(int profile, const AiCookFood& food, int item, int pot, int frames_left, int recipient_atk = 0, int prep = 700) {
    AiCookRecipeInput in = {};
    in.item = item;
    in.pot = pot;
    in.variant = ai_cook_cookware_variant(pot);
    in.special = ai_cook_special_ingredient(item, 2);
    in.frames_left = frames_left;
    in.prep_frames = prep;
    in.margin_frames = 120;
    in.seasonings_present = 0x15;
    in.seasonings_wanted = ai_cook_weights(profile)->seasonings;
    in.recipient = recipient_atk >= 0 ? 1 : -1;
    in.estimated[1] = recipient_atk;
    AiCookRecipeResult r;
    ai_cook_evaluate_recipe(ai_cook_weights(profile), &food, &in, &r);
    return r;
}

void RecipeScoringTest(const std::vector<uint8_t>& image) {
    AiCookFood table[64];
    int first = 0;
    ai_cooking_read_food_table(image.data(), image.size(), ai_cooking_find_food_table(image.data(), image.size()), table, 64, &first);
    const AiCookFood& dragon = table[151 - 113];
    const AiCookFood& chicken = table[152 - 113];
    const AiCookFood& heart = table[147 - 113];
    for (int profile = 0; profile < 6; ++profile) {
        // Native bonuses decide: the rare dishes beat chicken for every profile while there is time.
        CHECK(Score(profile, dragon, 151, 0, 6000).score > Score(profile, heart, 147, 0, 6000).score);
        CHECK(Score(profile, heart, 147, 0, 6000).score > Score(profile, chicken, 152, 0, 6000).score);
        // Time: a recipe that cannot finish is rejected, not ranked.
        CHECK(Score(profile, dragon, 151, 0, 600).reject != nullptr);
        CHECK(Score(profile, dragon, 151, 0, 1000).reject == nullptr);
    }
    // The Gourmet Cook values a rare ingredient more than the Traditional Cook does.
    const float gourmet_gap = Score(3, dragon, 151, 0, 6000).score - Score(3, chicken, 152, 0, 6000).score;
    const float traditional_gap = Score(0, dragon, 151, 0, 6000).score - Score(0, chicken, 152, 0, 6000).score;
    CHECK(gourmet_gap > traditional_gap);
    // A recipient with a lot of Attack already gains more from the Defense dish; the pan and the pot dishes differ.
    for (int profile : {1, 4}) {
        const float pan = Score(profile, dragon, 151, 0, 6000, 60).score, pot = Score(profile, dragon, 151, 1, 6000, 60).score;
        CHECK(pot > pan);
        CHECK(Score(profile, dragon, 151, 0, 6000, 0).score > pan);
    }
    // Fast Cook: the same dish scores higher the sooner it is done.
    CHECK(Score(5, heart, 147, 0, 6000, 0, 500).score > Score(5, heart, 147, 0, 6000, 0, 1000).score);
    CHECK(ai_cook_need_factor(1, 0) == 1.0f && ai_cook_need_factor(1, 20) < ai_cook_need_factor(1, 5));
    CHECK(ai_cook_weights(6) == nullptr && ai_cook_weights(3)->seasonings == 3 && ai_cook_weights(3)->rarity > ai_cook_weights(0)->rarity);
    CHECK(ai_cook_absent_reason(151, 2) == AI_COOK_NOT_UNLOCKED_BY_BOSS_OR_ROUTE && ai_cook_absent_reason(151, 0) == AI_COOK_NOT_AVAILABLE_IN_THIS_CAMP);
    CHECK(ai_cook_absent_reason(152, 2) == AI_COOK_AVAILABILITY_UNKNOWN && ai_cook_absent_reason(152, -1) == AI_COOK_AVAILABILITY_UNKNOWN);
    CHECK(ai_cook_special_ingredient(127, 2) && !ai_cook_special_ingredient(127, 0) && !ai_cook_special_ingredient(152, 2));
}

const Event* FirstEvent(const char* name, size_t from = 0) {
    for (size_t i = from; i < g_events.size(); ++i)
        if (g_events[i].name == name) return &g_events[i];
    return nullptr;
}

int Field(const std::string& fields, const char* key) {
    const size_t at = fields.find(std::string("\"") + key + "\":");
    return at == std::string::npos ? -9999 : std::atoi(fields.c_str() + at + std::strlen(key) + 3);
}

// One Gourmet Cook with rare ingredients on the table cooks a special dish, seasons it with distinct seasonings and lifts
// it at level 3.
void GourmetCampTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    g_model = &model;
    Forced forced({{1, AI_COOK_GOURMET_PROFILE}});
    const AiCookCamp camp = Camp(1);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 3500; ++frame) model.Step();
        ai_cooking_print_summary(&model.w);
    }
    g_model = nullptr;
    if (const char* dump = std::getenv("DCP_AI_COOKING_TEST_DUMP")) {
        std::ofstream out(dump);
        out << "{\"seq\":0,\"f\":0,\"ev\":\"CAPTURE_START\",\"version\":2,\"camp\":\"A\",\"seed\":\"0x1\"}\n";
        int seq = 1;
        for (const Event& e : g_events)
            out << "{\"seq\":" << seq++ << ",\"f\":" << seq << ",\"ev\":\"" << e.name << "\",\"seat\":" << e.seat << (e.fields.empty() ? "" : ",") << e.fields << "}\n";
    }
    if (std::getenv("DCP_AI_COOKING_TEST_VERBOSE")) {
        int shown = 0;
        for (const Event& e : g_events)
            if (shown < 14 && (e.name.rfind("RECIPE_", 0) == 0 || e.name == "SEASONING_PLAN" || e.name == "SEASONING_ACCEPTED" || e.name == "BONUS_ESTIMATE" ||
                               e.name == "COOKWARE_TYPE_SELECTED" || e.name == "GOURMET_RECIPE_COMPLETED" || e.name == "GOURMET_ASSIGNED"))
                std::fprintf(stderr, "%s %s\n", e.name.c_str(), e.fields.c_str()), ++shown;
    }
    const AiCookSeatSummary* s = ai_cooking_summary(1);
    CHECK(s->profile == AI_COOK_GOURMET_PROFILE && s->placed >= 1 && s->served >= 1);
    CHECK(Count("GOURMET_ASSIGNED") == 1 && Count("RECIPE_EVALUATED") >= 1 && Count("COOKWARE_TYPE_SELECTED") >= 1);
    const Event* selected = FirstEvent("RECIPE_SELECTED");
    CHECK(selected && selected->fields.find("\"special\":1") != std::string::npos);
    CHECK(selected && selected->fields.find("\"cookware\":") != std::string::npos && selected->fields.find("\"dish\":") != std::string::npos);
    if (Count("SEASONING_PLAN") < 1 || Count("BONUS_ESTIMATE") < 1 || Count("GOURMET_RECIPE_COMPLETED") < 1)
        std::printf("plan %d estimate %d completed %d served %u placed %u\n", Count("SEASONING_PLAN"), Count("BONUS_ESTIMATE"),
                    Count("GOURMET_RECIPE_COMPLETED"), s->served, s->placed);
    CHECK(Count("SEASONING_PLAN") >= 1 && Count("BONUS_ESTIMATE") >= 1 && Count("GOURMET_RECIPE_COMPLETED") >= 1);
    // Distinct seasonings are accepted across the camp's dishes, and no accepted seasoning repeats a type on a dish.
    int new_types = 0;
    for (const Event& e : g_events) {
        if (e.name != "SEASONING_ACCEPTED") continue;
        new_types += e.fields.find("\"new_type\":1") != std::string::npos;
        CHECK(e.fields.find("\"new_type\":0") == std::string::npos);
    }
    CHECK(new_types >= 2);
    // The level the dish was lifted at: level 3 (the game stores 0.3 at level 4).
    bool lifted_at_three = false;
    for (const Event& e : g_events)
        lifted_at_three |= e.name == "DISH_STATE" && e.fields.find("\"to\":\"READY_FOR_REMOVAL\"") != std::string::npos &&
                           e.fields.find("cookware level 3") != std::string::npos;
    CHECK(lifted_at_three && Count("REMOVAL_LEVEL_FALLBACK") == 0);
}

// Without rare ingredients the Gourmet Cook records the missing ones and the fallback, and keeps cooking.
void CommonOnlyCampTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    for (int item : {119, 123, 129}) {
        AiCookObject* o = model.Unit(140 + (item == 123 ? 0 : item == 129 ? 4 : 5));
        CHECK(o && o->item == item);
        if (o) model.Remove(o);
    }
    g_model = &model;
    Forced forced({{1, AI_COOK_GOURMET_PROFILE}});
    const AiCookCamp camp = Camp(1);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 3000; ++frame) model.Step();
    }
    g_model = nullptr;
    const AiCookSeatSummary* s = ai_cooking_summary(1);
    CHECK(s->placed >= 1 && s->served >= 1);
    CHECK(Count("RARE_INGREDIENT_UNAVAILABLE") >= 3 && Count("RECIPE_FALLBACK") >= 1);
    const Event* missing = FirstEvent("RARE_INGREDIENT_UNAVAILABLE");
    CHECK(missing && missing->fields.find("NOT_UNLOCKED_BY_BOSS_OR_ROUTE") != std::string::npos);
    const Event* selected = FirstEvent("RECIPE_SELECTED");
    CHECK(selected && selected->fields.find("\"special\":0") != std::string::npos);
}

// The player takes the ingredient the companion planned: the reservation is dropped and another recipe is chosen.
void HumanTakesIngredientTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    g_model = &model;
    Forced forced({{1, AI_COOK_GOURMET_PROFILE}});
    const AiCookCamp camp = Camp(1);
    int taken = -1;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 2400; ++frame) {
            model.Step();
            const Event* planned = FirstEvent("RECIPE_SELECTED");
            if (planned && taken < 0) {
                taken = Field(planned->fields, "ingredient_unit");
                AiCookObject* o = model.Unit(taken);
                if (o) {
                    o->state = AI_COOK_FOOD_HELD;
                    model.w.seats[0].held = o->address;
                }
            }
        }
    }
    g_model = nullptr;
    CHECK(taken >= 0);
    int picks_of_taken = 0, later_choice = 0;
    for (const Event& e : g_events) {
        picks_of_taken += e.name == "NATIVE_ACTION_REQUEST" && Field(e.fields, "target_unit") == taken && e.fields.find("PICK_INGREDIENT") != std::string::npos;
        later_choice += e.name == "RECIPE_SELECTED" && Field(e.fields, "ingredient_unit") != taken;
    }
    CHECK(picks_of_taken == 0 && later_choice >= 1);
    CHECK(Count("TARGET_REJECTED") >= 1 || Count("RECIPE_SELECTED") >= 2);
}

// When the game refuses a level-3 lift the companions fall back to level 4 and still serve.
void RemovalFallbackTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    model.lift_level = 4;
    g_model = &model;
    Forced forced({{1, 0}});
    const AiCookCamp camp = Camp(1);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 4500; ++frame) model.Step();
    }
    g_model = nullptr;
    // Each dish falls back to level 4 on its own after two refusals; the whole camp only after four with no level-3 lift ever accepted.
    CHECK(Count("REMOVAL_LEVEL_FALLBACK") <= 1);
    CHECK(Count("OPTIMAL_REMOVAL_WINDOW") >= 2);
    CHECK(ai_cooking_summary(1)->served >= 1);
    CHECK(ai_cooking_summary(1)->removed >= 1);
}

// The same seed gives the same camp: assignment and the first recipe decisions; another seed may differ.
void SeedDeterminismTest() {
    SetFoodTable();
    auto run = [](uint32_t seed) {
        g_events.clear();
        ai_cooking_set_event_sink(PendingSink);
        Model model(3);
        g_model = &model;
        const AiCookCamp camp = Camp(seed);
        {
            Quiet quiet;
            ai_cooking_begin(&camp, &model.w);
            for (int frame = 0; frame < 900; ++frame) model.Step();
        }
        g_model = nullptr;
        std::string trace;
        for (int seat = 1; seat <= 3; ++seat) trace += std::to_string(ai_cooking_summary(seat)->profile) + ",";
        for (const Event& e : g_events)
            if (e.name == "RECIPE_SELECTED") trace += std::to_string(e.seat) + ":" + std::to_string(Field(e.fields, "ingredient_unit")) + ":" + std::to_string(Field(e.fields, "pot")) + ";";
        return trace;
    };
    const std::string first = run(0x1234), again = run(0x1234);
    CHECK(first == again && first.find(';') != std::string::npos);
    int gourmet_seats = 0;
    for (uint32_t seed = 1; seed < 40; ++seed) {
        run(seed);
        int gourmet = 0;
        for (int seat = 1; seat <= 3; ++seat) gourmet += ai_cooking_summary(seat)->profile == AI_COOK_GOURMET_PROFILE;
        CHECK(gourmet == 1);
        for (int seat = 1; seat <= 3; ++seat)
            if (ai_cooking_summary(seat)->profile == AI_COOK_GOURMET_PROFILE) gourmet_seats |= 1 << seat;
    }
    CHECK(gourmet_seats == 0xe);
}

// ---- Regression cases from capture 697 (DCP-6A3F82) ----

AiCookObject FoodAt(int unit, int item, int state, float x, float y) {
    AiCookObject o = {};
    o.address = 0x10000u * uint64_t(unit);
    o.unit = unit;
    o.subtype = 16 + (unit - 140);
    o.group = AI_COOK_FOOD;
    o.index = unit - 140;
    o.item = item;
    o.state = state;
    o.x = o.touch_x = x;
    o.y = o.touch_y = y;
    o.positioned = x != 0.0f || y != 0.0f;
    o.linked = o.target = o.level = o.placer = o.bites = -1;
    return o;
}

// Unit 152 (item 123) stood at (-394, 61); its hover was "learned" at the human cursor's (0, 0), where the game reported it
// while it spawned at the origin. That point sent a companion circling the middle of the camp for 37 seconds.
void StaleHoverPointTest() {
    ai_cooking_forget_hover();
    AiCookWorld w = {};
    w.playing = 1;
    w.frames_left = 5000;
    for (AiCookSeat& s : w.seats) s.hover_unit = -1;
    w.seats[0].kind = AI_COOK_SEAT_HUMAN;
    w.seats[0].has_cursor = 1;
    w.objects[w.object_count++] = FoodAt(152, 123, 11, -394.0f, 61.0f);
    float x = 0, y = 0;
    for (int repeat = 0; repeat < 6; ++repeat) {
        w.seats[0].x = w.seats[0].y = 0.0f;
        w.seats[0].hover_unit = 152;
        ai_cooking_learn_hover(&w);
    }
    CHECK(!ai_cooking_learned_point(152, AI_COOK_CARRY_NONE, &x, &y));
    // Hovers near the touch point are kept (captures show hits 150 units away).
    for (int repeat = 0; repeat < 4; ++repeat) {
        w.seats[0].x = -394.0f + 120.0f;
        w.seats[0].y = 61.0f - 30.0f;
        w.seats[0].hover_unit = 152;
        ai_cooking_learn_hover(&w);
    }
    CHECK(ai_cooking_learned_point(152, AI_COOK_CARRY_NONE, &x, &y) && x == -274.0f && y == 31.0f);
    // An object still at the origin has no touch point to compare with: nothing is learned.
    AiCookWorld spawn = {};
    for (AiCookSeat& s : spawn.seats) s.hover_unit = -1;
    spawn.seats[0].kind = AI_COOK_SEAT_HUMAN;
    spawn.seats[0].has_cursor = 1;
    spawn.object_count = 1;
    spawn.objects[0] = FoodAt(153, 115, 128, 0.0f, 0.0f);
    for (int repeat = 0; repeat < 4; ++repeat) {
        spawn.seats[0].hover_unit = 153;
        ai_cooking_learn_hover(&spawn);
    }
    CHECK(!ai_cooking_learned_point(153, AI_COOK_CARRY_NONE, &x, &y));
    ai_cooking_forget_hover();
}

// An ingredient the native hover never reports: the search is bounded, the object stays unavailable across the watchdog
// replan, and the companion cooks something else.
void UnreachableIngredientTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    g_model = &model;
    Forced forced({{1, 0}});
    const AiCookCamp camp = Camp(5);
    int unreachable = -1;
    unsigned marked_at = 0;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 2400; ++frame) {
            model.Step();
            const Event* selected = FirstEvent("TARGET_SELECTED");
            if (selected && unreachable < 0 && Field(selected->fields, "unit") >= 0) {
                unreachable = Field(selected->fields, "unit");
                model.unreachable_unit = unreachable;
            }
            if (!marked_at) {
                const Event* marked = FirstEvent("TARGET_TEMPORARILY_INACCESSIBLE");
                if (marked) marked_at = marked->frame;
            }
        }
    }
    g_model = nullptr;
    CHECK(unreachable >= 0);
    CHECK(Count("TARGET_SEARCH_STARTED") >= 1 && Count("TARGET_SEARCH_EXHAUSTED") >= 1 && Count("TARGET_TEMPORARILY_INACCESSIBLE") >= 1);
    CHECK(Count("TARGET_REJECTION_HISTORY") >= 1 && Count("TARGET_RESELECTED") >= 1);
    const Event* started = FirstEvent("TARGET_SEARCH_STARTED");
    const Event* exhausted = FirstEvent("TARGET_SEARCH_EXHAUSTED");
    CHECK(started && exhausted && exhausted->frame - started->frame <= 140);
    const Event* inaccessible = FirstEvent("TARGET_TEMPORARILY_INACCESSIBLE");
    CHECK(inaccessible && Field(inaccessible->fields, "unit") == unreachable && Field(inaccessible->fields, "strikes") == 1);
    int selections_while_unavailable = 0;
    for (const Event& e : g_events)
        selections_while_unavailable += e.name == "RECIPE_SELECTED" && marked_at && e.frame > marked_at && e.frame < marked_at + 470 &&
                                        Field(e.fields, "ingredient_unit") == unreachable;
    CHECK(selections_while_unavailable == 0);
    CHECK(ai_cooking_summary(1)->picked >= 1 && ai_cooking_summary(1)->served >= 1);
    // However the failure is repeated, the wasted search time stays small next to the 37 seconds of capture 697.
    int wasted = 0;
    for (const Event& e : g_events)
        if (e.name == "ACTION_METRICS" && e.fields.find("\"result\":\"failed\"") != std::string::npos) wasted += Field(e.fields, "search_frames");
    CHECK(wasted <= 3 * 140);
}

// Capture 697: an empty plate that a cursor visited rests at state 1 and was read as busy for the rest of the camp, so the
// Wizard's plate (which resets after every meal) received 8 of 11 meals.
void PlateStateFairnessTest(uint32_t seed) {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(3);
    model.plate_hover_states = true;
    g_model = &model;
    Forced forced({{1, 0}, {2, 2}, {3, 5}});
    const AiCookCamp camp = Camp(seed);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 5400; ++frame) model.Step();
        ai_cooking_print_summary(&model.w);
    }
    g_model = nullptr;
    const Event* report = FirstEvent("CAMP_REPORT");
    CHECK(report != nullptr);
    int fills[4] = {};
    if (report) {
        const size_t at = report->fields.find("\"plate_fills\":[");
        if (at != std::string::npos) std::sscanf(report->fields.c_str() + at, "\"plate_fills\":[%d,%d,%d,%d]", &fills[0], &fills[1], &fills[2], &fills[3]);
    }
    const int total = fills[1] + fills[2] + fills[3];
    CHECK(total >= 6);
    for (int seat = 1; seat <= 3; ++seat) CHECK(fills[seat] >= 1 && fills[seat] * 100 <= total * 60);
    CHECK(Count("RECIPIENT_RANKING") >= 1);
}

// The recipient's plate becomes occupied while the dish is carried towards it: another recipient is chosen at once, the
// dish is kept and no geometry search starts.
void PlateBusyReplanTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(2);
    g_model = &model;
    Forced forced({{1, 0}, {2, 0}});
    const AiCookCamp camp = Camp(3);
    bool occupied = false;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 3000; ++frame) {
            model.Step();
            AiCookSeatStatus status = {};
            if (!occupied && ai_cooking_seat_status(1, &status) && !std::strcmp(status.action, "SERVE_DISH")) {
                occupied = true;
                for (int p = 1; p <= 2; ++p) {
                    AiCookObject* plate = model.Of(AI_COOK_PLATE, p);
                    plate->linked = 900 + p;
                    plate->state = AI_COOK_PLATE_EATING;
                    plate->bites = 2;
                    model.Timer(plate) = 100000;
                }
            }
        }
    }
    g_model = nullptr;
    CHECK(occupied);
    CHECK(Count("PLATE_BUSY_REPLAN", 1) >= 1);
    const Event* replan = FirstEvent("PLATE_BUSY_REPLAN");
    CHECK(replan && replan->fields.find("occupied") != std::string::npos);
    bool serve_failed = false;
    for (const Event& e : g_events) serve_failed |= e.name == "FAIL" && e.seat == 1 && e.fields.find("\"action\":\"SERVE_DISH\"") != std::string::npos;
    CHECK(!serve_failed);
    CHECK(ai_cooking_summary(1)->served >= 1 && model.sub6 >= 1);
}

// The Gourmet Cook reserves its first recipe before the other companions choose theirs; the hold ends with that choice.
void GourmetFirstTest() {
    for (int gourmet = 1; gourmet <= 3; ++gourmet) {
        for (uint32_t seed = 1; seed <= 3; ++seed) {
            SetFoodTable();
            g_events.clear();
            ai_cooking_set_event_sink(PendingSink);
            Model model(3);
            g_model = &model;
            Forced forced({{gourmet, AI_COOK_GOURMET_PROFILE}, {gourmet % 3 + 1, 5}, {(gourmet + 1) % 3 + 1, 2}});
            const AiCookCamp camp = Camp(seed * 77u + uint32_t(gourmet));
            {
                Quiet quiet;
                ai_cooking_begin(&camp, &model.w);
                for (int frame = 0; frame < 400; ++frame) model.Step();
            }
            g_model = nullptr;
            const Event* first = FirstEvent("RECIPE_SELECTED");
            CHECK(first && first->seat == gourmet);
            CHECK(Count("GOURMET_INITIAL_PRIORITY") == 1);
            const Event* priority = FirstEvent("GOURMET_INITIAL_PRIORITY");
            CHECK(priority && priority->seat == gourmet && priority->fields.find("first recipe reserved") != std::string::npos);
            int others_selected = 0;
            for (const Event& e : g_events)
                if (e.name == "RECIPE_SELECTED" && e.seat != gourmet) {
                    ++others_selected;
                    CHECK(first && e.frame >= first->frame && e.frame < 220);
                }
            CHECK(others_selected == 2);
        }
    }
}

// A seasoning that cannot be finished before the dish stops being perfect is skipped, and one already in hand is put down.
void SeasoningQualityTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    g_model = &model;
    Forced forced({{1, AI_COOK_GOURMET_PROFILE}});
    const AiCookCamp camp = Camp(2);
    bool forced_level = false;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 4200; ++frame) {
            model.Step();
            if (!forced_level && ai_cooking_seat_carry(&model.w, 1, nullptr) == AI_COOK_CARRY_SEASONING) {
                for (int pot = 0; pot < 4; ++pot) {
                    AiCookObject* cookware = model.Of(AI_COOK_COOKWARE, pot);
                    if (cookware->placer == 1 && cookware->linked >= 0 && cookware->level >= 0 && cookware->level < 3) {
                        cookware->level = 3;
                        cookware->state = AI_COOK_POT_COOKING;
                        model.Timer(cookware) = 0;
                        forced_level = true;
                    }
                }
            }
        }
        ai_cooking_print_summary(&model.w);
    }
    g_model = nullptr;
    CHECK(forced_level);
    CHECK(Count("SEASONING_CANCELLED") >= 1);
    CHECK(ai_cooking_summary(1)->served >= 1);
    const Event* report = FirstEvent("CAMP_REPORT");
    unsigned lifted[5] = {};
    if (report) {
        const size_t at = report->fields.find("\"removed_at_level\":[");
        if (at != std::string::npos)
            std::sscanf(report->fields.c_str() + at, "\"removed_at_level\":[%u,%u,%u,%u,%u]", &lifted[0], &lifted[1], &lifted[2], &lifted[3], &lifted[4]);
    }
    CHECK(lifted[3] >= 1 && lifted[4] == 0);
    CHECK(Count("OPTIMAL_REMOVAL_WINDOW") >= 2);
    // With a level-3 time of 300 frames the window after the safety margin is 150: no seasoning is started at level 3.
    for (const Event& e : g_events)
        if (e.name == "SEASONING_SKIPPED_FOR_QUALITY") CHECK(Field(e.fields, "needed_frames") > Field(e.fields, "window_left_frames"));
}

// A stir window that opens while the companion walks to a seasoning takes priority: the optional pick is deferred, not failed.
void StirPriorityTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    g_model = &model;
    Forced forced({{1, AI_COOK_GOURMET_PROFILE}});
    const AiCookCamp camp = Camp(2);
    bool opened = false;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 900; ++frame) {
            model.Step();
            AiCookSeatStatus status = {};
            if (!opened && ai_cooking_seat_status(1, &status) && !std::strcmp(status.action, "PICK_SEASONING")) {
                for (int pot = 0; pot < 4; ++pot) {
                    AiCookObject* cookware = model.Of(AI_COOK_COOKWARE, pot);
                    if (cookware->placer != 1 || cookware->linked < 0) continue;
                    cookware->level = 1;
                    cookware->state = AI_COOK_POT_HIGHLIGHTED;
                    model.Timer(cookware) = 0;
                    opened = true;
                }
            }
        }
    }
    g_model = nullptr;
    CHECK(opened);
    bool deferred = false;
    for (const Event& e : g_events) deferred |= e.name == "ACTION_DEFERRED" && e.fields.find("stir window") != std::string::npos;
    CHECK(deferred);
    CHECK(ai_cooking_summary(1)->stirs_accepted >= 1);
    for (const Event& e : g_events) CHECK(!(e.name == "FAIL" && e.fields.find("\"action\":\"PICK_SEASONING\"") != std::string::npos));
}

// A refused lift is a per-dish matter: it is retried at level 3 and the camp keeps level-3 lifting.
void LiftRecoveryTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    model.decline_lifts = 1;
    g_model = &model;
    Forced forced({{1, 0}});
    const AiCookCamp camp = Camp(1);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 4000; ++frame) model.Step();
        ai_cooking_print_summary(&model.w);
    }
    g_model = nullptr;
    CHECK(model.sub14_remove >= 2 && model.sub5 >= 1);
    CHECK(Count("REMOVAL_LEVEL_FALLBACK") == 0);
    bool refused = false, lifted_at_three = false;
    for (const Event& e : g_events) {
        refused |= e.name == "OPTIMAL_REMOVAL_WINDOW" && e.fields.find("lift_refused") != std::string::npos;
        lifted_at_three |= e.name == "OPTIMAL_REMOVAL_WINDOW" && e.fields.find("\"phase\":\"lifted\"") != std::string::npos && Field(e.fields, "level") == 3;
    }
    CHECK(refused && lifted_at_three);
    CHECK(ai_cooking_summary(1)->served >= 1);
}

// A new camp starts clean: the plate bites of the last camp are not read as a meal eaten in the new one.
void SessionResetTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    {
        Model model(1);
        g_model = &model;
        Forced forced({{1, 0}});
        const AiCookCamp camp = Camp(4);
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 3000; ++frame) {
            model.Step();
            const AiCookObject* plate = model.Of(AI_COOK_PLATE, 1);
            if (plate->linked >= 0 && plate->bites == 2 && model.w.frame > 200) {
                ai_cooking_end();
                break;
            }
        }
        g_model = nullptr;
    }
    CHECK(Count("EAT_OBSERVED") >= 0);
    g_events.clear();
    Model next(1);
    g_model = &next;
    Forced forced({{1, 0}});
    const AiCookCamp camp = Camp(5);
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &next.w);
        for (int frame = 0; frame < 5; ++frame) next.Step();
    }
    g_model = nullptr;
    CHECK(Count("EAT_OBSERVED") == 0);
    CHECK(Count("SESSION_STATE_RESET") == 1);
    const Event* reset = FirstEvent("SESSION_STATE_RESET");
    CHECK(reset && reset->fields.find("\"initial_plate_bites\":[0,0,0,0]") != std::string::npos);
}

// A recipe changed by a cookware replan is reported as a replan of the same plan, not as a second selected recipe.
void ReplanConsistencyTest() {
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1);
    g_model = &model;
    Forced forced({{1, 0}});
    const AiCookCamp camp = Camp(6);
    bool blocked = false;
    int freed_at = -1;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < 700; ++frame) {
            model.Step();
            if (!blocked && ai_cooking_seat_carry(&model.w, 1, nullptr) == AI_COOK_CARRY_FOOD) {
                blocked = true;
                freed_at = int(model.w.frame) + 40;
                for (int pot = 0; pot < 4; ++pot) {
                    AiCookObject* cookware = model.Of(AI_COOK_COOKWARE, pot);
                    cookware->linked = 800 + pot;
                    cookware->placer = 0;
                    cookware->level = 1;
                    cookware->state = AI_COOK_POT_COOKING;
                }
            }
            if (freed_at >= 0 && int(model.w.frame) == freed_at) {
                AiCookObject* cookware = model.Of(AI_COOK_COOKWARE, 3);
                cookware->linked = -1;
                cookware->level = -1;
                cookware->placer = -1;
                cookware->state = AI_COOK_IDLE;
            }
        }
    }
    g_model = nullptr;
    CHECK(blocked);
    CHECK(Count("RECIPE_REPLANNED") >= 1);
    CHECK(Count("RECIPE_SELECTED") == 1);
    const Event* replanned = FirstEvent("RECIPE_REPLANNED");
    CHECK(replanned && replanned->fields.find("previous_dish") != std::string::npos && replanned->fields.find("cause") != std::string::npos);
    CHECK(ai_cooking_summary(1)->placed >= 1 && model.Of(AI_COOK_COOKWARE, 3)->placer == 1);
}

// Capture 697 measured 508-549 frames to level 3 with two stirs and 1013-1037 without for 420-frame levels (775 for 300).
void EstimateAgainstCaptureTest() {
    for (const int table_frames : {420, 300}) {
        AiCookFood table[40] = {};
        for (int i = 5; i < 40; ++i) {
            table[i] = {{table_frames, table_frames, table_frames}, 3 * table_frames, 1000, 0, {}, {}};
            for (int v = 0; v < 2; ++v) {
                const int bonus[4] = {800, 200, 200, 200};
                std::memcpy(table[i].bonus[v], bonus, sizeof(bonus));
            }
            for (float& m : table[i].seasoning) m = 1.2f;
        }
        ai_cooking_set_food_table(table, 113, 40);
        g_events.clear();
        ai_cooking_set_event_sink(PendingSink);
        Model model(1);
        g_model = &model;
        Forced forced({{1, 0}});
        const AiCookCamp camp = Camp(8);
        {
            Quiet quiet;
            ai_cooking_begin(&camp, &model.w);
            for (int frame = 0; frame < 2500; ++frame) model.Step();
        }
        g_model = nullptr;
        int seen = 0;
        for (const Event& e : g_events) {
            if (e.name != "ESTIMATED_COMPLETION") continue;
            ++seen;
            const int best = Field(e.fields, "ready_best_frames"), expected = Field(e.fields, "ready_expected_frames"),
                      conservative = Field(e.fields, "ready_conservative_frames");
            CHECK(conservative == 180 + 2 * table_frames);
            CHECK(best == 180 + 2 * std::min(table_frames, 170) && best >= 500 && best <= 560);
            CHECK(best <= expected && expected <= conservative);
            if (table_frames == 420) CHECK(conservative >= 1013 - 10 && conservative <= 1037 + 10);
            if (table_frames == 300) CHECK(conservative >= 775 - 10 && conservative <= 775 + 10);
        }
        CHECK(seen >= 1);
        CHECK(Count("ACTUAL_COMPLETION") >= 1);
    }
    SetFoodTable();
}

// Capture 697 camp B: Harpy Egg started with 24 seconds left (levels of 640 frames) and never finished.
void SetLongDishTable() {
    AiCookFood table[40] = {};
    for (int i = 5; i < 40; ++i) {
        table[i] = {{640, 640, 300}, 1580, 8000, 0, {}, {}};
        for (int v = 0; v < 2; ++v) {
            const int bonus[4] = {2000, 400, 400, 400};
            std::memcpy(table[i].bonus[v], bonus, sizeof(bonus));
        }
        for (float& m : table[i].seasoning) m = 1.2f;
    }
    ai_cooking_set_food_table(table, 113, 40);
}

void LateCampFeasibilityTest() {
    SetLongDishTable();
    for (const int frames_left : {1450, 2300}) {
        g_events.clear();
        ai_cooking_set_event_sink(PendingSink);
        Model model(1, frames_left);
        g_model = &model;
        Forced forced({{1, 5}});
        const AiCookCamp camp = Camp(9);
        {
            Quiet quiet;
            ai_cooking_begin(&camp, &model.w);
            for (int frame = 0; frame < frames_left - 2; ++frame) model.Step();
        }
        g_model = nullptr;
        const AiCookSeatSummary* s = ai_cooking_summary(1);
        if (frames_left == 1450) {
            CHECK(s->placed == 0);
            CHECK(Count("TIME_REJECTION") >= 1 || Count("WAIT") >= 1);
        } else {
            CHECK(s->placed >= 1 && s->served == s->placed);
        }
    }
    SetFoodTable();
}

// Stop Cooking Timer holds the countdown: the time limits stop applying, and come back with the countdown.
struct FrozenRun {
    int placed = 0, served = 0, rejections = 0, frames_left_after = 0, driven = 0;
};

FrozenRun RunFrozen(int frames_left, int profile, int frozen, int steps, int unfreeze_after = -1) {
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(1, frames_left);
    model.w.time_frozen = frozen;
    g_model = &model;
    Forced forced({{1, profile}});
    const AiCookCamp camp = Camp(9);
    FrozenRun run;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int frame = 0; frame < steps; ++frame) {
            if (frame == unfreeze_after) model.w.time_frozen = 0;
            model.Step();
            run.driven += ai_cooking_driven_mask() != 0;
        }
    }
    g_model = nullptr;
    const AiCookSeatSummary* s = ai_cooking_summary(1);
    run.placed = s->placed;
    run.served = s->served;
    run.rejections = Count("TIME_REJECTION");
    run.frames_left_after = model.w.frames_left;
    return run;
}

void FrozenTimerTest() {
    SetLongDishTable();
    for (const int seconds : {1, 5, 10}) {
        const int frames = seconds * 60;
        const FrozenRun normal = RunFrozen(frames, 5, 0, 600);
        CHECK(normal.placed == 0 && normal.served == 0); // the original limit: nothing fits
        const FrozenRun frozen = RunFrozen(frames, 5, 1, 3500);
        CHECK(frozen.placed >= 1 && frozen.served >= 1 && frozen.rejections == 0);
        CHECK(frozen.frames_left_after == frames); // the AI never moves the countdown
    }
    for (int profile = 0; profile < 6; ++profile) {
        const FrozenRun frozen = RunFrozen(300, profile, 1, 3500);
        CHECK(frozen.placed >= 1 && frozen.rejections == 0);
    }
    // A companion that already gave up for lack of time resumes as soon as the countdown is held.
    {
        g_events.clear();
        ai_cooking_set_event_sink(PendingSink);
        Model model(1, 1450);
        g_model = &model;
        Forced forced({{1, 5}});
        const AiCookCamp camp = Camp(9);
        int placed_before = -1, first_after = -1;
        {
            Quiet quiet;
            ai_cooking_begin(&camp, &model.w);
            for (int frame = 0; frame < 400; ++frame) model.Step();
            placed_before = ai_cooking_summary(1)->placed;
            const int waits = Count("WAIT") + Count("TIME_REJECTION");
            CHECK(placed_before == 0 && waits >= 1);
            model.w.time_frozen = 1;
            for (int frame = 0; frame < 1200 && first_after < 0; ++frame) {
                model.Step();
                if (ai_cooking_summary(1)->placed > 0) first_after = frame;
            }
        }
        CHECK(first_after >= 0 && model.w.frames_left == 1450 - 400);
        // The restrictions return with the countdown: what is in the pot finishes, nothing new starts.
        const unsigned placed_frozen = ai_cooking_summary(1)->placed;
        model.w.time_frozen = 0;
        model.w.frames_left = 1350;
        {
            Quiet quiet;
            for (int frame = 0; frame < 1300; ++frame) model.Step();
        }
        CHECK(ai_cooking_summary(1)->placed == placed_frozen);
        g_model = nullptr;
    }
    // Held, released and held again.
    {
        const FrozenRun repeated = RunFrozen(300, 5, 1, 3000, 1200);
        CHECK(repeated.placed >= 1 && repeated.frames_left_after < 300);
    }
    // An ended countdown is never revived by the flag.
    {
        const FrozenRun ended = RunFrozen(0, 5, 1, 600);
        CHECK(ended.placed == 0 && ended.driven == 0);
    }
    SetFoodTable();
}

}  // namespace

// ---- Whole camps: A, B and C with one to three companions, from the opening to the end of the timer ----

// Each camp's dishes and seasonings, boss ingredients first; RecipeTableTest checks the camp lists against the game.
const int kCampFood[3][7] = {{119, 123, 129, 122, 124, 126, 120}, {132, 139, 130, 133, 135, 136, 137}, {151, 147, 142, 141, 145, 148, 152}};
const int kCampSeasonings[3][3] = {{113, 114, 115}, {113, 115, 116}, {113, 115, 117}};

void Stock(Model& model, int camp) {
    model.w.camp = camp;
    model.food_home.clear();
    int slot = 0;
    for (int i = 0; i < model.w.object_count; ++i) {
        AiCookObject& o = model.w.objects[i];
        if (o.group != AI_COOK_FOOD) continue;
        o.item = slot < 7 ? kCampFood[camp][slot] : kCampSeasonings[camp][slot - 7];
        model.food_home[o.item] = {o.x, o.y};
        ++slot;
    }
    CHECK(slot == 10);
}

bool InCamp(int item, int camp) {
    for (int food : kCampFood[camp]) if (food == item) return true;
    for (int seasoning : kCampSeasonings[camp]) if (seasoning == item) return true;
    return false;
}

unsigned Activity() {
    unsigned total = 0;
    for (int seat = 1; seat < 4; ++seat) {
        const AiCookSeatSummary* s = ai_cooking_summary(seat);
        total += s->picked + s->placed + s->removed + s->served + s->eat_clicks + s->stirs_attempted + s->requested;
    }
    return total;
}

bool FullCampSession(int variant, int companions, uint32_t seed, bool first, int8_t profiles[4]) {
    static const char* const kCampNames[] = {"A", "B", "C"};
    const int failures = g_failures;
    SetFoodTable();
    g_events.clear();
    ai_cooking_set_event_sink(PendingSink);
    Model model(companions);
    Stock(model, variant);
    g_model = &model;
    AiCookCamp camp = Camp(seed);
    camp.camp = kCampNames[variant];
    camp.forget_previous = first ? 1 : 0;
    unsigned at_expiry = 0, after = 0;
    int driven_after_expiry = 0;
    {
        Quiet quiet;
        ai_cooking_begin(&camp, &model.w);
        for (int seat = 1; seat < 4; ++seat) {
            const AiCookSeatSummary* s = ai_cooking_summary(seat);
            CHECK(s->picked == 0 && s->placed == 0 && s->served == 0 && s->eaten_bites == 0 && s->cycles_completed == 0);
        }
        CHECK(!ai_cooking_served_any());
        AiCookObject* human_pot = model.Of(AI_COOK_COOKWARE, 3);
        human_pot->linked = 500;
        human_pot->placer = 0;
        human_pot->level = 1;
        human_pot->state = AI_COOK_POT_COOKING;
        while (model.w.frames_left > 0) model.Step();
        at_expiry = Activity();
        for (int frame = 0; frame < 120; ++frame) {
            model.Step();
            driven_after_expiry += ai_cooking_driven_mask() != 0;
        }
        after = Activity();
        ai_cooking_print_summary(&model.w);
        ai_cooking_end();
    }
    g_model = nullptr;
    CHECK(ai_cooking_driven_mask() == 0 && driven_after_expiry == 0 && after == at_expiry);
    CHECK(Count("FLOW_ASSIGNED") == companions && Count("CAMP_REPORT") == 1 && Count("SEAT_REPORT") == companions);
    std::set<int> used;
    int gourmet_seat = -1;
    unsigned served = 0;
    for (int seat = 0; seat < 4; ++seat) {
        const AiCookSeatSummary* s = ai_cooking_summary(seat);
        profiles[seat] = int8_t(s->profile);
        if (seat == 0 || seat > companions) {
            CHECK(s->profile == -1 && s->picked == 0);
            continue;
        }
        used.insert(s->profile);
        if (s->profile == AI_COOK_GOURMET_PROFILE) gourmet_seat = seat;
        CHECK(s->picked >= 1 && s->placed >= 1 && s->removed >= 1 && s->served >= 1 && s->cycles_completed >= 1);
        CHECK(s->confirmed <= s->requested);
        for (int r = companions + 1; r < 4; ++r) CHECK(s->served_to[r] == 0);
        served += s->served;
    }
    CHECK(int(used.size()) == companions && gourmet_seat > 0);
    CHECK(served <= unsigned(model.sub6) && Count("EAT_OBSERVED") >= 1);
    for (int item : model.picked_items) CHECK(InCamp(item, variant));
    const AiCookObject* human_pot = model.Of(AI_COOK_COOKWARE, 3);
    CHECK(human_pot->linked == 500 && human_pot->placer == 0);
    for (const Event& e : g_events)
        if (e.name == "NATIVE_ACTION_REQUEST" || e.name == "RESERVATION") CHECK(e.fields.find("\"pot\":3,") == std::string::npos);
    const Event* gourmet_first = nullptr;
    for (const Event& e : g_events)
        if (e.name == "RECIPE_SELECTED" && e.seat == gourmet_seat) {
            gourmet_first = &e;
            break;
        }
    CHECK(gourmet_first && gourmet_first->fields.find("\"special\":1") != std::string::npos);
    CHECK(model.presses_while_pending == 0 && model.stale_stick_frames == 0);
    const bool ok = g_failures == failures;
    std::printf("AI-COOKING-SESSION|camp %s|companions %d|cooks %d/%d/%d|served %u|bites %d|%s\n", kCampNames[variant], companions,
                profiles[1], profiles[2], profiles[3], served, Count("EAT_OBSERVED"), ok ? "PASS" : "FAIL");
    return ok;
}

// Camps A, B and C in turn for one, two and three companions: the camp's own ingredients, a guaranteed Gourmet Cook,
// distinct cooks, the player's dish left alone, serving and eating, nothing driven after the timer, and each next camp
// drawn again without carrying anything over.
void CampSessionsTest() {
    for (int camp = 0; camp < 3; ++camp) {
        for (int item : kCampFood[camp]) CHECK(ai_cook_ingredient(item) && (ai_cook_ingredient(item)->camps >> camp & 1u));
        CHECK(ai_cook_special_ingredient(kCampFood[camp][0], camp) && ai_cook_special_ingredient(kCampFood[camp][1], camp));
        for (int seasoning : kCampSeasonings[camp]) CHECK(ai_cook_absent_reason(seasoning, camp) != AI_COOK_NOT_AVAILABLE_IN_THIS_CAMP);
    }
    bool ok = true;
    for (int companions = 1; companions <= 3; ++companions) {
        int8_t previous[4] = {-1, -1, -1, -1};
        for (int variant = 0; variant < 3; ++variant) {
            int8_t profiles[4];
            ok &= FullCampSession(variant, companions, 0x5a17u + 97u * unsigned(companions) + unsigned(variant), variant == 0, profiles);
            for (int seat = 1; variant > 0 && seat <= companions; ++seat) {
                if (companions == 1) CHECK(profiles[seat] == AI_COOK_GOURMET_PROFILE);
                else CHECK(profiles[seat] != previous[seat]);
            }
            std::memcpy(previous, profiles, sizeof(previous));
        }
    }
    g_sessions = ok;
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) g_require_images |= !std::strcmp(argv[i], "--require-images");
    CaptureSemanticsTest();
    HoverLearningTest();
    AssignmentTest();
    FlowTablesTest();
    SettingTest();
    ContractCampTest(0x9c6f83);
    {
        Forced forced({{1, 0}, {2, 1}, {3, 4}});
        ContractCampTest(1);
    }
    SeedDeterminismTest();
    GourmetCampTest();
    CommonOnlyCampTest();
    HumanTakesIngredientTest();
    RemovalFallbackTest();
    StaleHoverPointTest();
    UnreachableIngredientTest();
    PlateStateFairnessTest(11);
    PlateStateFairnessTest(23);
    PlateBusyReplanTest();
    GourmetFirstTest();
    SeasoningQualityTest();
    StirPriorityTest();
    LiftRecoveryTest();
    SessionResetTest();
    ReplanConsistencyTest();
    EstimateAgainstCaptureTest();
    LateCampFeasibilityTest();
    FrozenTimerTest();
    MultitaskingTest();
    PlateCacheTest();
    LateCampTest();
    EstimateTest();
    HumanReserveTest();
    StationGeometryTest();
    StationDeclineTest();
    UnresponsiveGameTest();
    HoverMismatchTest();
    TimerTest();
    CampSessionsTest();
    SiteTests();
    NativeGateTest();
    NativeLayoutTest();
    NativeInputTest();
    PrintMatrix();
    std::printf("AI Cooking tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
