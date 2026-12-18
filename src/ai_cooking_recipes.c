#include "ai_cooking_recipes.h"

#include <string.h>

static const AiCookIngredient kIngredients[AI_COOK_INGREDIENT_COUNT] = {
    {118, "Smoked Meat", "Ham Steak", "Ham Soup", 1},
    {119, "Chimera Meat", "Chimera Steak", "Chimera Pot Roast", 1},
    {120, "Rabbit Meat", "Seared Hare", "Rabbit Stew", 1},
    {121, "Killer Rabbit Meat", "Killer Rabbit Filet", "Killer Rabbit Royale", 1},
    {122, "Salamander", "Roasted Salamander", "Diced Salamander Soup", 1},
    {123, "Gazer Eye", "Deep-fried Gazer", "Gazer Soup", 1},
    {124, "Herring", "Deep-fried Herrings", "Herring Soup", 1},
    {125, "Oyster", "Sauteed Oysters", "Oyster Stew", 1},
    {126, "Mussels", "Paella with Mussels", "Mussels Bouillabaisse", 1},
    {127, "Barracuda", "Barracuda Meuniere", "Creamy Barracuda Stew", 5},
    {128, "Lobster", "Lobster Thermidor", "Lobster Soup", 1},
    {129, "Kraken", "Deep-fried Kraken", "Kraken Cacciatore", 1},
    {130, "Pea", "Pea Croquettes", "Pea Potage", 2},
    {131, "Wild Boar Meat", "Boar Piccata", "Slow-cooked Boar Stew", 2},
    {132, "Minotaur Tongue", "Sauteed Minotaur Tongue", "Stewed Minotaur Tongue", 2},
    {133, "Escargot", "Escargot", "Snail Soup", 2},
    {134, "Bat", "Stir-fried Bat", "Bat Soup", 2},
    {135, "Cabbage", "Stuffed Cabbage", "Cabbage Soup", 2},
    {136, "Green Onion", "Onion Rings", "Onion Soup", 2},
    {137, "Carrot", "Sauteed Carrots", "Carrot Soup", 2},
    {138, "Snake Meat", "Grilled Snake", "Snake Stew", 2},
    {139, "Harpy Egg", "Harpy Egg Omelette", "Harpy Egg Drop Soup", 2},
    {140, "Enoki", "Grilled Enoki Mushrooms", "Enoki Mushroom Soup", 4},
    {141, "Potato", "French Fries", "Potato Potage", 4},
    {142, "Sliced Myconid", "Sauteed Myconid", "Myconid Soup", 4},
    {143, "Sliced Worm", "Julienned Sauteed Worms", "Gelatinous Worm Soup", 4},
    {144, "Smoked Beast Meat", "Smoked Beast Cutlet", "Hearty Meat Soup", 4},
    {145, "Wheat", "Toasted Bread", "Macaroni Soup", 4},
    {146, "Scorpion", "Deep-fried Scorpion", "Scorpion Soup", 4},
    {147, "Demon Heart", "Sauteed Demon Heart", "Demon Heart Soup", 4},
    {148, "Bean", "Fried Beans", "Bean Soup", 4},
    {149, "Salt Pork", "Roast Ham Steak", "Roast Ham Soup", 4},
    {150, "Wyvern Meat", "Wyvern Steak", "Stewed Wyvern Soup", 4},
    {151, "Red Dragon Meat", "Red Dragon Steak", "Red Dragon Stew", 4},
    {152, "Chicken", "Roasted Chicken", "Chicken Soup", 4},
};

static const char *const kSeasoningNames[AI_COOK_SEASONING_TYPES] = {"Salt", "Garlic", "Sake", "Spices", "Pepper"};
static const unsigned kSeasoningCamps[AI_COOK_SEASONING_TYPES] = {7, 1, 7, 2, 4};

static const AiCookBossGate kBossGates[] = {
    {119, 7, 2, 118}, {121, 8, 2, 120}, {123, 8, 1, 122}, {127, 6, 1, 149}, {129, 0, 2, 128}, {132, 1, 1, 131},
    {139, 3, 1, 138}, {142, 4, 1, 141}, {143, 4, 1, 144}, {147, 5, 2, 146}, {150, 6, 1, 152}, {151, 6, 2, 152},
};

static const float kLevelQuality[5] = {0.2f, 0.2f, 0.6f, 1.0f, 0.3f};
static const float kNeedReference[AI_COOK_BONUS_KINDS] = {40.0f, 20.0f, 20.0f, 30.0f};
static const char *const kAvailability[] = {"AVAILABLE",       "TEMPORARILY_UNAVAILABLE", "HELD_BY_HUMAN",
                                            "HELD_BY_COMPANION", "RESERVED",              "RESPAWNING",
                                            "NOT_AVAILABLE_IN_THIS_CAMP", "NOT_UNLOCKED_BY_BOSS_OR_ROUTE", "UNKNOWN"};

/* Indexed by profile: Traditional, Host Helper, Multitasking, Gourmet, Party Support, Fast. */
static const AiCookWeights kWeights[6] = {
    {.bonus = {1.0f, 2.0f, 2.0f, 1.0f}, .need = 0.3f, .balance = 1.0f, .rarity = 0.0f, .value = 0.5f, .variety = 0.15f,
     .seconds = 0.05f, .travel = 1.0f, .contention = 6.0f, .per_time = 0, .spread = 0.20f, .seasonings = 2},
    {.bonus = {1.0f, 2.2f, 2.2f, 0.6f}, .need = 0.8f, .balance = 0.3f, .rarity = 0.15f, .value = 0.4f, .variety = 0.15f,
     .seconds = 0.05f, .travel = 1.0f, .contention = 6.0f, .per_time = 0, .spread = 0.15f, .seasonings = 2},
    {.bonus = {1.0f, 2.0f, 2.0f, 1.0f}, .need = 0.3f, .balance = 0.3f, .rarity = 0.10f, .value = 0.5f, .variety = 0.15f,
     .seconds = 0.12f, .travel = 2.0f, .contention = 8.0f, .per_time = 0, .spread = 0.20f, .seasonings = 1},
    {.bonus = {1.0f, 2.0f, 2.0f, 1.5f}, .need = 0.4f, .balance = 0.2f, .rarity = 0.50f, .value = 1.0f, .variety = 0.10f,
     .seconds = 0.02f, .travel = 0.3f, .contention = 6.0f, .per_time = 0, .spread = 0.08f, .seasonings = 3},
    {.bonus = {1.0f, 2.0f, 2.0f, 1.0f}, .need = 0.9f, .balance = 0.4f, .rarity = 0.10f, .value = 0.4f, .variety = 0.15f,
     .seconds = 0.05f, .travel = 1.0f, .contention = 6.0f, .per_time = 0, .spread = 0.20f, .seasonings = 2},
    {.bonus = {1.0f, 2.0f, 2.0f, 1.0f}, .need = 0.3f, .balance = 0.0f, .rarity = 0.0f, .value = 0.5f, .variety = 0.10f,
     .seconds = 0.0f, .travel = 1.5f, .contention = 6.0f, .per_time = 1, .spread = 0.10f, .seasonings = 1},
};

const AiCookIngredient *ai_cook_ingredient(int item) {
    const int index = item - AI_COOK_FIRST_INGREDIENT;
    return index >= 0 && index < AI_COOK_INGREDIENT_COUNT ? &kIngredients[index] : NULL;
}

const char *ai_cook_seasoning_name(int item) {
    const int type = item - AI_COOK_FIRST_SEASONING;
    return type >= 0 && type < AI_COOK_SEASONING_TYPES ? kSeasoningNames[type] : "?";
}

const AiCookBossGate *ai_cook_boss_gate(int item) {
    for (size_t i = 0; i < sizeof(kBossGates) / sizeof(kBossGates[0]); ++i)
        if (kBossGates[i].item == item) return &kBossGates[i];
    return NULL;
}

int ai_cook_special_ingredient(int item, int camp) {
    if (!ai_cook_boss_gate(item)) return 0;
    return item != 127 || camp == 2;
}

const char *ai_cook_availability_name(AiCookAvailability state) {
    return (unsigned)state <= AI_COOK_AVAILABILITY_UNKNOWN ? kAvailability[state] : "?";
}

AiCookAvailability ai_cook_absent_reason(int item, int camp) {
    if (camp < 0 || camp > 2) return AI_COOK_AVAILABILITY_UNKNOWN;
    unsigned camps = 0;
    if (ai_cooking_is_seasoning(item)) camps = kSeasoningCamps[item - AI_COOK_FIRST_SEASONING];
    else if (ai_cook_ingredient(item)) camps = ai_cook_ingredient(item)->camps;
    else return AI_COOK_AVAILABILITY_UNKNOWN;
    if (!(camps >> camp & 1u)) return AI_COOK_NOT_AVAILABLE_IN_THIS_CAMP;
    if (ai_cook_special_ingredient(item, camp)) return AI_COOK_NOT_UNLOCKED_BY_BOSS_OR_ROUTE;
    return AI_COOK_AVAILABILITY_UNKNOWN;
}

int ai_cook_cookware_variant(int pot) {
    return pot == 1 || pot == 2;
}

const char *ai_cook_cookware_name(int pot) {
    return ai_cook_cookware_variant(pot) ? "Cooking Pot" : "Frying Pan";
}

const char *ai_cook_dish_name(int item, int variant) {
    const AiCookIngredient *ing = ai_cook_ingredient(item);
    return ing ? (variant ? ing->pot_dish : ing->pan_dish) : "?";
}

float ai_cook_level_quality(int level) {
    return level >= 0 && level <= 4 ? kLevelQuality[level] : 1.0f;
}

float ai_cook_quality(const AiCookFood *food, int level, unsigned seasoning_mask) {
    float quality = ai_cook_level_quality(level);
    for (int k = 0; food && k < AI_COOK_SEASONING_TYPES; ++k)
        if ((seasoning_mask >> k & 1u) && food->seasoning[k] > 0.0f) quality *= food->seasoning[k];
    return quality;
}

void ai_cook_dish_bonuses(const AiCookFood *food, int variant, float quality, int out[AI_COOK_BONUS_KINDS]) {
    for (int k = 0; k < AI_COOK_BONUS_KINDS; ++k)
        out[k] = food ? (int)((float)food->bonus[variant ? 1 : 0][k] / 100.0f * quality + 0.45f) : 0;
}

int ai_cook_seasoning_order(const AiCookFood *food, unsigned present_mask, int out[AI_COOK_SEASONING_TYPES]) {
    int count = 0;
    for (int k = 0; k < AI_COOK_SEASONING_TYPES; ++k)
        if (present_mask >> k & 1u) out[count++] = k;
    for (int i = 1; food && i < count; ++i)
        for (int j = i; j > 0 && food->seasoning[out[j]] > food->seasoning[out[j - 1]]; --j) {
            const int t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return count;
}

const AiCookWeights *ai_cook_weights(int profile) {
    return profile >= 0 && profile < 6 ? &kWeights[profile] : NULL;
}

float ai_cook_need_factor(int kind, int estimated) {
    if (kind < 0 || kind >= AI_COOK_BONUS_KINDS || estimated <= 0) return 1.0f;
    return 1.0f / (1.0f + (float)estimated / kNeedReference[kind]);
}

void ai_cook_evaluate_recipe(const AiCookWeights *w, const AiCookFood *food, const AiCookRecipeInput *in,
                             AiCookRecipeResult *out) {
    memset(out, 0, sizeof(*out));
    if (!w || !food) {
        out->reject = "no native food record";
        return;
    }
    const int need = in->safe_frames > in->prep_frames ? in->safe_frames : in->prep_frames;
    if (!in->time_unbounded && need + in->margin_frames > in->frames_left) {
        out->reject = "cannot finish before the timer";
        return;
    }
    int order[AI_COOK_SEASONING_TYPES];
    const int present = ai_cook_seasoning_order(food, in->seasonings_present, order);
    const int planned = in->seasonings_wanted < present ? in->seasonings_wanted : present;
    unsigned mask = 0;
    for (int i = 0; i < planned; ++i) mask |= 1u << order[i];
    out->seasonings = planned;
    out->quality = ai_cook_quality(food, AI_COOK_BEST_LEVEL, mask);
    ai_cook_dish_bonuses(food, in->variant, out->quality, out->bonus);
    float benefit = 0.0f;
    for (int k = 0; k < AI_COOK_BONUS_KINDS; ++k) {
        const float scale = in->recipient >= 0 ? (1.0f - w->need) + w->need * ai_cook_need_factor(k, in->estimated[k]) : 1.0f;
        out->useful[k] = (float)out->bonus[k] * scale;
        benefit += w->bonus[k] * out->useful[k];
    }
    const float weaker = out->useful[1] < out->useful[2] ? out->useful[1] : out->useful[2];
    benefit += w->balance * weaker + w->value * (float)food->value / 1000.0f * out->quality;
    if (in->special) benefit *= 1.0f + w->rarity;
    float variety = 1.0f - w->variety * (float)(in->repeats < 4 ? in->repeats : 4);
    if (variety < 0.3f) variety = 0.3f;
    benefit *= variety;
    out->benefit = benefit;
    const float seconds = (float)in->prep_frames / 60.0f;
    out->score = w->per_time ? benefit * 10.0f / (seconds + 8.0f) : benefit - w->seconds * seconds;
    out->score -= w->travel * in->travel / 100.0f + w->contention * (float)in->contention;
}

const char *ai_cook_bonus_source_name(AiCookBonusSource source) {
    static const char *const names[] = {"unknown", "estimated", "derived from observed native quality"};
    return (unsigned)source <= AI_COOK_BONUS_DERIVED ? names[source] : "?";
}
