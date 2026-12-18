/* AI Companion Cooking recipe knowledge: the names and camp lists of the game's ingredients, how the game turns a dish
 * into quality and bonuses, and the transparent scoring that ranks recipes. Planning only: nothing here changes what the
 * game computes. docs/COOKING_RECIPES.md lists the data; docs/AI_COOKING.md explains the weights. */
#ifndef DCP_AI_COOKING_RECIPES_H
#define DCP_AI_COOKING_RECIPES_H

#include "ai_cooking.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    AI_COOK_FIRST_INGREDIENT = 118,
    AI_COOK_INGREDIENT_COUNT = 35,
    AI_COOK_SEASONING_TYPES = 5,
    AI_COOK_BONUS_KINDS = 4, /* HP, ATK, DEF, SCORE */
    AI_COOK_BEST_LEVEL = 3
};

typedef struct {
    int item;
    const char *name, *pan_dish, *pot_dish;
    unsigned camps; /* bit 0..2: camp A..C */
} AiCookIngredient;

const AiCookIngredient *ai_cook_ingredient(int item);
const char *ai_cook_seasoning_name(int item);

/* The boss ingredient `item` replaces `replaces` once round `round` was cleared on route `route`. */
typedef struct {
    int item, round, route, replaces;
} AiCookBossGate;
const AiCookBossGate *ai_cook_boss_gate(int item);
/* Special ingredients are the boss ones; Barracuda only counts in camp C, where it replaces Salt Pork. */
int ai_cook_special_ingredient(int item, int camp);

typedef enum {
    AI_COOK_AVAILABLE,
    AI_COOK_TEMPORARILY_UNAVAILABLE,
    AI_COOK_HELD_BY_HUMAN,
    AI_COOK_HELD_BY_COMPANION,
    AI_COOK_RESERVED,
    AI_COOK_RESPAWNING,
    AI_COOK_NOT_AVAILABLE_IN_THIS_CAMP,
    AI_COOK_NOT_UNLOCKED_BY_BOSS_OR_ROUTE,
    AI_COOK_AVAILABILITY_UNKNOWN
} AiCookAvailability;
const char *ai_cook_availability_name(AiCookAvailability state);
/* The reason a listed ingredient has no object in the camp; `camp` is 0..2 or -1 when unknown. */
AiCookAvailability ai_cook_absent_reason(int item, int camp);

/* Cookware 0 and 3 are frying pans, 1 and 2 cooking pots: the game picks the bonus block and the dish name from it. */
int ai_cook_cookware_variant(int pot);
const char *ai_cook_cookware_name(int pot);
const char *ai_cook_dish_name(int item, int variant);

float ai_cook_level_quality(int level);
/* The quality the game gives a dish: the level's multiplier times the multiplier of each distinct seasoning applied. */
float ai_cook_quality(const AiCookFood *food, int level, unsigned seasoning_mask);
/* The percentages the game applies at the three bites for a quality: trunc(block / 100 * quality + 0.45). */
void ai_cook_dish_bonuses(const AiCookFood *food, int variant, float quality, int out[AI_COOK_BONUS_KINDS]);
/* The seasoning types (0..4) of `present_mask` best first for this food; returns how many. */
int ai_cook_seasoning_order(const AiCookFood *food, unsigned present_mask, int out[AI_COOK_SEASONING_TYPES]);

/* How a profile weighs a recipe; every value is in the scoring unit "points" documented in docs/AI_COOKING.md. */
typedef struct {
    float bonus[AI_COOK_BONUS_KINDS]; /* points per useful percentage point of HP, ATK, DEF, SCORE */
    float need;                       /* 0..1: how much the recipient's current bonuses scale the benefit */
    float balance;                    /* points per percentage point of the smaller of ATK and DEF */
    float rarity;                     /* fraction added to the benefit of a special ingredient */
    float value;                      /* points per 1000 native score value times quality */
    float variety;                    /* fraction of benefit lost per earlier dish of the same item in the camp */
    float seconds;                    /* points lost per second of preparation */
    float travel;                     /* points lost per 100 cursor units */
    float contention;                 /* points lost per other companion planning the same item or cookware */
    int per_time;                     /* the benefit is divided by the preparation time instead */
    float spread;                     /* candidates within this fraction of the best are comparably useful */
    int seasonings;                   /* distinct seasonings the strategy wants */
} AiCookWeights;
const AiCookWeights *ai_cook_weights(int profile);

typedef struct {
    int item, pot, variant;
    int special;
    int frames_left, prep_frames, margin_frames;
    int time_unbounded;          /* the camp countdown is held: frames_left limits nothing */
    int safe_frames;             /* the time the dish must fit into; prep_frames when 0 */
    unsigned seasonings_present; /* bit per seasoning type */
    int seasonings_wanted;
    int recipient;               /* seat or -1 */
    int estimated[AI_COOK_BONUS_KINDS]; /* the recipient's estimated bonuses in percent */
    int repeats;                 /* dishes of this item already made in the camp */
    float travel;                /* cursor units to the ingredient and the cookware */
    int contention;
} AiCookRecipeInput;

typedef struct {
    float score, quality, benefit;
    int bonus[AI_COOK_BONUS_KINDS];
    float useful[AI_COOK_BONUS_KINDS];
    int seasonings;
    const char *reject; /* NULL when the recipe is feasible */
} AiCookRecipeResult;

/* Scores one recipe. The result never feeds back into the game. */
void ai_cook_evaluate_recipe(const AiCookWeights *weights, const AiCookFood *food, const AiCookRecipeInput *in,
                             AiCookRecipeResult *out);

/* How much more of a bonus is worth to a recipient who already has `estimated` percent of it (strategy, not native). */
float ai_cook_need_factor(int kind, int estimated);

/* The honest label of a bonus: what the game state proves and what the AI only counts. */
typedef enum { AI_COOK_BONUS_UNKNOWN, AI_COOK_BONUS_ESTIMATED, AI_COOK_BONUS_DERIVED } AiCookBonusSource;
const char *ai_cook_bonus_source_name(AiCookBonusSource source);

#ifdef __cplusplus
}
#endif

#endif
