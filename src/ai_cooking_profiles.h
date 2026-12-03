/* AI Companion Cooking flows: six fixed action sequences, run by the executor in ai_cooking.c through the game's own
 * cursor and confirm input. docs/AI_COOKING.md describes the tables in ai_cooking_profiles.c. */
#ifndef DCP_AI_COOKING_PROFILES_H
#define DCP_AI_COOKING_PROFILES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AI_COOK_PROFILE_COUNT 6
#define AI_COOK_GOURMET_PROFILE 3
#define AI_COOK_FLOW_MAX 24

typedef enum {
    AI_COOK_OP_RESERVE_COOKWARE,
    AI_COOK_OP_SELECT_INGREDIENT,
    AI_COOK_OP_PICK_INGREDIENT,
    AI_COOK_OP_PLACE_INGREDIENT,
    AI_COOK_OP_PICK_SEASONING,
    AI_COOK_OP_APPLY_SEASONING,
    AI_COOK_OP_MONITOR_COOKING,
    AI_COOK_OP_STIR,
    AI_COOK_OP_REMOVE_DISH,
    AI_COOK_OP_SELECT_RECIPIENT,
    AI_COOK_OP_SERVE_DISH,
    AI_COOK_OP_REPEAT,
    AI_COOK_OP_COUNT
} AiCookOp;

/* Which dish of the companion a step works on; the last two are bound when the step starts. */
enum { AI_COOK_SLOT_FIRST, AI_COOK_SLOT_SECOND, AI_COOK_SLOT_CLOSEST, AI_COOK_SLOT_REMAINING };

enum {
    AI_COOK_STEP_OPTIONAL = 1,        /* skipped when its native precondition does not hold */
    AI_COOK_STEP_STIRS = 2,           /* monitoring performs every stir the cookware allows */
    AI_COOK_STEP_SECOND_SEASONING = 4,
    AI_COOK_STEP_NEW_INGREDIENT = 8,  /* prefers an item other than the previous cycle's */
    AI_COOK_STEP_IF_SAFE = 16         /* leaves the cookware the others and the player need */
};

typedef struct {
    AiCookOp op;
    uint8_t slot;
    uint8_t flags;
} AiCookFlowStep;

typedef enum { AI_COOK_FOOD_ANY, AI_COOK_FOOD_REGULAR, AI_COOK_FOOD_SPECIAL, AI_COOK_FOOD_FAST } AiCookFoodPolicy;
typedef enum {
    AI_COOK_SERVE_COMPANION,
    AI_COOK_SERVE_HUMAN_FIRST,
    AI_COOK_SERVE_LEAST_FED,
    AI_COOK_SERVE_NEAREST
} AiCookServePolicy;

typedef struct {
    int id;
    const char *name;
    AiCookFlowStep steps[AI_COOK_FLOW_MAX];
    int step_count;
    AiCookFoodPolicy food;
    AiCookServePolicy serve;
    int sticky_cookware;              /* returns to the cookware it used while it stays available */
    int season_percent;               /* chance that an optional first seasoning is wanted */
    int second_season_percent;
    int season_min_frames;            /* no seasoning with less camp time left */
    int reaction_min, reaction_max;   /* frames between one confirmed action and the next plan */
    int settle_min, settle_max;       /* frames resting on a verified target before the press */
    int hold_min, hold_max;           /* confirm button hold, within the human reference's range */
    int curve_percent;                /* how far a long move bends away from the straight line */
    int pause_percent, pause_min, pause_max;
    int finish_margin;                /* camp frames a new dish needs beyond its estimate */
    int late_percent;                 /* below this share of the timer the camp is late */
} AiCookProfile;

const AiCookProfile *ai_cook_profile(int id);
const char *ai_cook_op_name(AiCookOp op);

/* A value that makes a 32-bit PRNG state for stream `stream` of `seed`; never zero. */
uint32_t ai_cook_stream(uint32_t seed, uint32_t stream);

/* One distinct profile for each seat in `eligible` (bit per seat), shuffled by `seed`: exactly one seat, chosen at
 * random and different from the previous camp's where there is a choice, is the Gourmet Cook; the others differ from
 * `previous` where the spare profiles allow it. Seats outside the mask get -1. Returns the number assigned. */
int ai_cook_assign(uint32_t seed, unsigned eligible, const int8_t previous[4], int8_t out[4]);

#ifdef __cplusplus
}
#endif

#endif
