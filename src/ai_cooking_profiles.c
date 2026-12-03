#include "ai_cooking_profiles.h"

#define STEP(op, slot, flags) {AI_COOK_OP_##op, AI_COOK_SLOT_##slot, (uint8_t)(flags)}
#define OPT AI_COOK_STEP_OPTIONAL
#define STIRS AI_COOK_STEP_STIRS
#define NEW AI_COOK_STEP_NEW_INGREDIENT

static const AiCookProfile kProfiles[AI_COOK_PROFILE_COUNT] = {
    {.id = 1,
     .name = "Traditional Cook",
     .steps = {STEP(RESERVE_COOKWARE, FIRST, 0), STEP(SELECT_INGREDIENT, FIRST, NEW), STEP(PICK_INGREDIENT, FIRST, 0),
               STEP(PLACE_INGREDIENT, FIRST, 0), STEP(PICK_SEASONING, FIRST, 0), STEP(APPLY_SEASONING, FIRST, 0),
               STEP(MONITOR_COOKING, FIRST, STIRS), STEP(REMOVE_DISH, FIRST, 0), STEP(SELECT_RECIPIENT, FIRST, 0),
               STEP(SERVE_DISH, FIRST, 0), STEP(REPEAT, FIRST, 0)},
     .step_count = 11,
     .food = AI_COOK_FOOD_REGULAR,
     .serve = AI_COOK_SERVE_COMPANION,
     .sticky_cookware = 1,
     .season_percent = 100,
     .second_season_percent = 55,
     .season_min_frames = 900,
     .reaction_min = 20, .reaction_max = 55,
     .settle_min = 6, .settle_max = 14,
     .hold_min = 5, .hold_max = 8,
     .curve_percent = 8,
     .pause_percent = 15, .pause_min = 25, .pause_max = 70,
     .finish_margin = 120,
     .late_percent = 28},
    {.id = 2,
     .name = "Host Helper",
     .steps = {STEP(RESERVE_COOKWARE, FIRST, 0), STEP(SELECT_INGREDIENT, FIRST, NEW), STEP(PICK_INGREDIENT, FIRST, 0),
               STEP(PLACE_INGREDIENT, FIRST, 0), STEP(PICK_SEASONING, FIRST, OPT), STEP(APPLY_SEASONING, FIRST, OPT),
               STEP(MONITOR_COOKING, FIRST, STIRS), STEP(SELECT_RECIPIENT, FIRST, 0), STEP(REMOVE_DISH, FIRST, 0),
               STEP(SERVE_DISH, FIRST, 0), STEP(REPEAT, FIRST, 0)},
     .step_count = 11,
     .food = AI_COOK_FOOD_ANY,
     .serve = AI_COOK_SERVE_HUMAN_FIRST,
     .sticky_cookware = 1,
     .season_percent = 60,
     .second_season_percent = 40,
     .season_min_frames = 900,
     .reaction_min = 15, .reaction_max = 45,
     .settle_min = 5, .settle_max = 12,
     .hold_min = 5, .hold_max = 8,
     .curve_percent = 6,
     .pause_percent = 10, .pause_min = 20, .pause_max = 50,
     .finish_margin = 120,
     .late_percent = 28},
    {.id = 3,
     .name = "Multitasking Cook",
     .steps = {STEP(RESERVE_COOKWARE, FIRST, 0), STEP(SELECT_INGREDIENT, FIRST, 0), STEP(PICK_INGREDIENT, FIRST, 0),
               STEP(PLACE_INGREDIENT, FIRST, 0), STEP(RESERVE_COOKWARE, SECOND, OPT | AI_COOK_STEP_IF_SAFE),
               STEP(SELECT_INGREDIENT, SECOND, OPT | NEW), STEP(PICK_INGREDIENT, SECOND, OPT),
               STEP(PLACE_INGREDIENT, SECOND, OPT), STEP(PICK_SEASONING, FIRST, OPT), STEP(APPLY_SEASONING, FIRST, OPT),
               STEP(STIR, FIRST, OPT), STEP(PICK_SEASONING, SECOND, OPT), STEP(APPLY_SEASONING, SECOND, OPT),
               STEP(STIR, SECOND, OPT), STEP(MONITOR_COOKING, CLOSEST, STIRS), STEP(REMOVE_DISH, CLOSEST, 0),
               STEP(SELECT_RECIPIENT, CLOSEST, 0), STEP(SERVE_DISH, CLOSEST, 0),
               STEP(MONITOR_COOKING, REMAINING, OPT | STIRS), STEP(REMOVE_DISH, REMAINING, OPT),
               STEP(SELECT_RECIPIENT, REMAINING, OPT), STEP(SERVE_DISH, REMAINING, OPT), STEP(REPEAT, FIRST, 0)},
     .step_count = 23,
     .food = AI_COOK_FOOD_ANY,
     .serve = AI_COOK_SERVE_COMPANION,
     .sticky_cookware = 1,
     .season_percent = 40,
     .season_min_frames = 1200,
     .reaction_min = 8, .reaction_max = 25,
     .settle_min = 3, .settle_max = 8,
     .hold_min = 5, .hold_max = 7,
     .curve_percent = 4,
     .pause_percent = 0, .pause_min = 0, .pause_max = 0,
     .finish_margin = 150,
     .late_percent = 33},
    {.id = 4,
     .name = "Gourmet Cook",
     .steps = {STEP(SELECT_INGREDIENT, FIRST, NEW), STEP(RESERVE_COOKWARE, FIRST, 0), STEP(PICK_INGREDIENT, FIRST, 0),
               STEP(PLACE_INGREDIENT, FIRST, 0), STEP(PICK_SEASONING, FIRST, 0), STEP(APPLY_SEASONING, FIRST, 0),
               STEP(STIR, FIRST, OPT), STEP(MONITOR_COOKING, FIRST, STIRS), STEP(REMOVE_DISH, FIRST, 0),
               STEP(SELECT_RECIPIENT, FIRST, 0), STEP(SERVE_DISH, FIRST, 0), STEP(REPEAT, FIRST, 0)},
     .step_count = 12,
     .food = AI_COOK_FOOD_SPECIAL,
     .serve = AI_COOK_SERVE_COMPANION,
     .sticky_cookware = 1,
     .season_percent = 100,
     .second_season_percent = 90,
     .season_min_frames = 1000,
     .reaction_min = 12, .reaction_max = 35,
     .settle_min = 8, .settle_max = 18,
     .hold_min = 6, .hold_max = 8,
     .curve_percent = 10,
     .pause_percent = 20, .pause_min = 30, .pause_max = 90,
     .finish_margin = 180,
     .late_percent = 30},
    {.id = 5,
     .name = "Party Support",
     .steps = {STEP(SELECT_RECIPIENT, FIRST, 0), STEP(RESERVE_COOKWARE, FIRST, 0), STEP(SELECT_INGREDIENT, FIRST, NEW),
               STEP(PICK_INGREDIENT, FIRST, 0), STEP(PLACE_INGREDIENT, FIRST, 0), STEP(PICK_SEASONING, FIRST, OPT),
               STEP(APPLY_SEASONING, FIRST, OPT), STEP(MONITOR_COOKING, FIRST, STIRS), STEP(REMOVE_DISH, FIRST, 0),
               STEP(SERVE_DISH, FIRST, 0), STEP(REPEAT, FIRST, 0)},
     .step_count = 11,
     .food = AI_COOK_FOOD_ANY,
     .serve = AI_COOK_SERVE_LEAST_FED,
     .sticky_cookware = 0,
     .season_percent = 55,
     .second_season_percent = 35,
     .season_min_frames = 900,
     .reaction_min = 18, .reaction_max = 45,
     .settle_min = 5, .settle_max = 12,
     .hold_min = 5, .hold_max = 8,
     .curve_percent = 8,
     .pause_percent = 10, .pause_min = 20, .pause_max = 50,
     .finish_margin = 120,
     .late_percent = 28},
    {.id = 6,
     .name = "Fast Cook",
     .steps = {STEP(SELECT_INGREDIENT, FIRST, 0), STEP(RESERVE_COOKWARE, FIRST, 0), STEP(PICK_INGREDIENT, FIRST, 0),
               STEP(PLACE_INGREDIENT, FIRST, 0), STEP(PICK_SEASONING, FIRST, OPT), STEP(APPLY_SEASONING, FIRST, OPT),
               STEP(MONITOR_COOKING, FIRST, STIRS), STEP(REMOVE_DISH, FIRST, 0), STEP(SELECT_RECIPIENT, FIRST, 0),
               STEP(SERVE_DISH, FIRST, 0), STEP(REPEAT, FIRST, 0)},
     .step_count = 11,
     .food = AI_COOK_FOOD_FAST,
     .serve = AI_COOK_SERVE_NEAREST,
     .sticky_cookware = 1,
     .season_percent = 30,
     .season_min_frames = 2400,
     .reaction_min = 3, .reaction_max = 10,
     .settle_min = 2, .settle_max = 5,
     .hold_min = 5, .hold_max = 6,
     .curve_percent = 3,
     .pause_percent = 0, .pause_min = 0, .pause_max = 0,
     .finish_margin = 60,
     .late_percent = 22},
};

static const char *const kOpNames[AI_COOK_OP_COUNT] = {
    "RESERVE_COOKWARE", "SELECT_INGREDIENT", "PICK_INGREDIENT", "PLACE_INGREDIENT", "PICK_SEASONING", "APPLY_SEASONING",
    "MONITOR_COOKING",  "STIR",              "REMOVE_DISH",     "SELECT_RECIPIENT", "SERVE_DISH",     "REPEAT"};

const AiCookProfile *ai_cook_profile(int id) {
    return id >= 0 && id < AI_COOK_PROFILE_COUNT ? &kProfiles[id] : (const AiCookProfile *)0;
}

const char *ai_cook_op_name(AiCookOp op) {
    return (unsigned)op < AI_COOK_OP_COUNT ? kOpNames[op] : "?";
}

uint32_t ai_cook_stream(uint32_t seed, uint32_t stream) {
    uint32_t z = seed + 0x9e3779b9u * (stream + 1u);
    z = (z ^ (z >> 16)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    z ^= z >> 16;
    return z ? z : 0x1u;
}

static uint32_t next(uint32_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

int ai_cook_assign(uint32_t seed, unsigned eligible, const int8_t previous[4], int8_t out[4]) {
    int others[AI_COOK_PROFILE_COUNT - 1], n = 0;
    for (int id = 0; id < AI_COOK_PROFILE_COUNT; ++id)
        if (id != AI_COOK_GOURMET_PROFILE) others[n++] = id;
    uint32_t rng = ai_cook_stream(seed, 0x5eed);
    for (int i = n - 1; i > 0; --i) {
        const int j = (int)(next(&rng) % (uint32_t)(i + 1));
        const int t = others[i];
        others[i] = others[j];
        others[j] = t;
    }
    int count = 0, seats[4];
    for (int seat = 0; seat < 4; ++seat) {
        out[seat] = -1;
        if (eligible >> seat & 1u) seats[count++] = seat;
    }
    if (!count) return 0;
    int pool[4], pool_count = 0;
    for (int i = 0; i < count; ++i)
        if (count < 2 || !previous || previous[seats[i]] != AI_COOK_GOURMET_PROFILE) pool[pool_count++] = seats[i];
    const int gourmet = pool_count ? pool[next(&rng) % (uint32_t)pool_count] : seats[0];
    out[gourmet] = AI_COOK_GOURMET_PROFILE;
    int slot = 0;
    for (int i = 0; i < count; ++i)
        if (seats[i] != gourmet) out[seats[i]] = (int8_t)others[slot++];
    if (!previous) return count;
    for (int i = 0; i < count; ++i) {
        const int seat = seats[i];
        if (seat == gourmet || out[seat] != previous[seat]) continue;
        for (int spare = slot; spare < n; ++spare) {
            if (others[spare] == previous[seat]) continue;
            const int taken = out[seat];
            out[seat] = (int8_t)others[spare];
            others[spare] = taken;
            break;
        }
    }
    return count;
}
