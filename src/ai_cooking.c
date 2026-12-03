#include "ai_cooking.h"

#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "ai_cooking_profiles.h"
#include "ai_cooking_recipes.h"

#define LOG "DEBUG_SAULO AI Cooking: "

enum {
    FPS = 60,
    SLOTS = 2,
    MOVE_LIMIT = 420,
    SEARCH_FRAMES_PICK = 120,
    SEARCH_FRAMES_PLACE = 330,
    SEARCH_FRAMES_OTHER = 240,
    ARRIVE_CHECK_FRAMES = 3,
    FOOD_HIT_RADIUS = 200,
    FAULT_SLOTS = 16,
    FAULT_MAX_FRAMES = 3600,
    GOURMET_FIRST_FRAMES = 150,
    STIR_BEST_FRAMES = 170,
    STIR_PRIOR_WEIGHT = 4,
    SEASON_SPEED = 7,
    SEASON_PICK_FRAMES = 70,
    SEASON_APPLY_FRAMES = 110,
    SEASON_CONSUME_FRAMES = 190,
    SEASON_SETTLE_FRAMES = 90,
    LIFT_RETRY_FRAMES = 45,
    LIFT_DISH_FAILURES = 2,
    LIFT_CAMP_FAILURES = 4,
    EAT_FIRST_BITE_FRAMES = 130,
    EXCESS_TRAVEL_FRAMES = 240,
    ARRIVE = 6,
    SEARCH_ARRIVE = 16,
    STOP_NEAR = 30,
    READY_PATIENCE = 8,
    AIM_JITTER = 2,
    IDLE_KINDS = 6,
    TIME_LOG_FRAMES = 300,
    HUMAN_IDLE_FRAMES = 240,
    SECOND_LOG_FRAMES = 600,
    FAIR_WEIGHT = 300,
    PENDING_WEIGHT = 200,
    NEVER_FED_BONUS = -150,
    NEAREST_UNKNOWN = 500,
    DROP_ARRIVE = 40,
    TAP_SPEED = 2,
    TAP_GAP = 4,
    CURVE_MIN = 160,
    HOVER_STABLE = 2,
    HOLD_EXTRA = 18,
    CARRY_SETTLE_MIN = 1,
    CARRY_SETTLE_MAX = 4,
    CONFIRM_FRAMES = 45,
    SEASON_ACCEPT_FRAMES = 260,
    EAT_CONFIRM_FRAMES = 40,
    STEP_FAILURES = 4,
    AVOID_FRAMES = 480,
    BLOCKER_FRAMES = 600,
    FIRST_LEVEL_FRAMES = 180,
    UNKNOWN_LEVEL_FRAMES = 480,
    PICK_PLACE_FRAMES = 180,
    REMOVE_FRAMES = 60,
    SERVE_FRAMES = 120,
    COAST_FRAMES = 2,
    EAT_WAIT = 20,
    STUCK_CARRY_FRAMES = 900,
    HOVER_UNITS = 128,
    HOVER_POINTS = 24,
    KEY_SLOTS = 32,
    CLEAR_CAP = 80,
    KEY_PLATE = 1000,
    KEY_COOKWARE = 2000,
    FOOD_TABLE = 64,
    SEARCH_POINTS = 64,
    STIR_LEVEL_LIMIT = 3,
    SAME_FAILURE_ESCALATE = 3,
    SAME_FAILURE_BACKOFF = 5,
    BACKOFF_FRAMES = 300,
    WAIT_LOG_FRAMES = 600,
    LEVEL3_SAFETY_FRAMES = 150,
    PLAN_CANDIDATES = 64,
    PLAN_LISTED = 5,
    WISH_LIMIT = 4
};

typedef enum { PH_NONE, PH_MOVE, PH_SEARCH, PH_SETTLE, PH_PRESS, PH_HELD, PH_RELEASE, PH_CONFIRM } Phase;
typedef enum {
    ACT_NONE,
    ACT_PICK_INGREDIENT,
    ACT_PLACE_INGREDIENT,
    ACT_PICK_SEASONING,
    ACT_APPLY_SEASONING,
    ACT_STIR,
    ACT_REMOVE_DISH,
    ACT_SERVE_DISH,
    ACT_EAT,
    ACT_CANCEL_OR_DROP
} ActKind;
typedef enum {
    DISH_NONE,
    DISH_COOKING,
    DISH_READY_FOR_REMOVAL,
    DISH_REMOVAL_REQUESTED,
    DISH_CARRIED,
    DISH_SERVING_REQUESTED,
    DISH_PLATE_FILLED,
    DISH_COOKWARE_CLEANUP_PENDING,
    DISH_COOKWARE_AVAILABLE
} DishPhase;
enum { CACHE_NONE, CACHE_HIT, CACHE_CROSS, CACHE_MISS };
typedef enum { RESULT_PENDING, RESULT_CONFIRMED, RESULT_REJECTED } Result;

static const char *const kPhaseNames[] = {"IDLE", "MOVE_TO_TARGET", "SEARCH_HOVER", "SETTLE", "BUTTON_PRESS",
                                          "BUTTON_HELD", "BUTTON_RELEASE", "WAIT_NATIVE_CONFIRMATION"};
static const char *const kActNames[] = {"NONE",          "PICK_INGREDIENT", "PLACE_INGREDIENT", "PICK_SEASONING",
                                        "APPLY_SEASONING", "STIR",          "REMOVE_DISH",      "SERVE_DISH",
                                        "EAT",           "CANCEL_OR_DROP"};
static const char *const kDishNames[] = {"NONE",          "COOKING",          "READY_FOR_REMOVAL",
                                         "REMOVAL_REQUESTED", "DISH_CARRIED", "SERVING_REQUESTED",
                                         "PLATE_FILLED",  "COOKWARE_CLEANUP_PENDING", "COOKWARE_AVAILABLE"};
static const char *const kCarryNames[] = {"none", "food", "seasoning", "dish"};

typedef struct {
    DishPhase phase;
    int pot, food_unit, item;
    int level, level_frame, placed_frame, pick_frame, est_ready, est_total;
    int seasonings, seasonings_wanted;
    int season_unit, season_frame; /* a seasoning released toward this dish, awaiting the game's acceptance */
    int season_item;               /* the item of that seasoning */
    int season_block_until;        /* no new seasoning is tried before this agent time */
    unsigned season_mask;          /* the distinct seasonings the game accepted, bit per type */
    int variant;                   /* the cookware kind: 0 frying pan, 1 cooking pot */
    int stirs;
    int recipient;
    int intended_recipient;
    int plan_rank;                 /* 0 when the plan was the best ranked recipe, 1 when an alternative was chosen */
    int lift_failures, lift_block_until, season_settle_until;
    int stirred_levels;            /* bit per level 1..2 that took a stir */
    int window_open_frames, window_level, window_logged;
    int est_best, est_expected, est_conservative;
    int level3_frame;
    int seasoning_skipped;
    int can_stir;
} Dish;

typedef struct {
    int valid, made;
    int unit, item, pot, variant, recipient;
    float score;
    int rank;
} RecipePlan;

typedef struct {
    int unit, strikes, until, wasted;
    float x, y;
} TargetFault;

typedef struct {
    unsigned selected, prepared, completed, fallbacks, failed;
    unsigned common_used, special_used;
    unsigned cookware_used[2];
    unsigned seasonings_accepted_by_type[AI_COOK_SEASONING_TYPES];
    unsigned served_dishes, intended_matched, replanned;
    unsigned prep_frames;
    int estimated[AI_COOK_BONUS_KINDS], observed[AI_COOK_BONUS_KINDS];
    unsigned top_available, top_completed;
    unsigned missing_special[AI_COOK_INGREDIENT_COUNT];
    char history[6][40];
    unsigned history_count;
} RecipeStats;

typedef struct {
    ActKind kind;
    int slot;
    int target_unit, hover_unit;
    int pot, recipient, food_unit, item;
    AiCookCarry context;
    float aim_x, aim_y;
    const char *aim_source;
    float wp_x, wp_y;
    int use_wp;
    Phase phase;
    int phase_frames, frames;
    int hold_target, hold;
    float search_x[SEARCH_POINTS], search_y[SEARCH_POINTS];
    int search_count, search_index;
    int settle, hover_stable, last_hover;
    int latch_seen, release_seen, moved_seen;
    int level_at_press, eat_bites, press_now;
    int cache;    /* CACHE_*: how the aim point was found */
    float press_x, press_y, path_len, prev_x, prev_y;
    int travel_frames, acquire_frames, hover_changes, search_rounds;
    int advances; /* the action is its flow step's own: confirming it completes the step */
    unsigned corr;
    float start_x, start_y;
    int arrive_frames, retargeted, search_frames, excess_logged;
    float direct_distance;
} Action;

typedef struct {
    const AiCookProfile *profile;
    int profile_id;
    uint32_t rng;
    int pc, step_begun, step_failures;
    int bound_closest;
    Dish dish[SLOTS];
    int reserved_pot[SLOTS];
    int planned_unit[SLOTS], planned_item[SLOTS];
    RecipePlan plan[SLOTS];
    RecipeStats recipes;
    int ranked_frame;
    int planned_recipient;
    int preferred_pot, last_pot, last_item;
    int last_recipient, repeat_recipient;
    Action act;
    int wait, now;
    float sign_x, sign_y, last_x, last_y, last_sx, last_sy;
    int wrong_x, wrong_y, moved;
    float vel, pos_x, pos_y;
    int moved_once;
    int last_tap;
    int progress_frame, blocker_frame, carry_since;
    const char *blocker;
    char blocker_text[128];
    TargetFault fault[FAULT_SLOTS];
    int search_frames, wasted_frames, inaccessible_marks, last_fault_unit, first_planned, gourmet_wait_logged, recipient_logged;
    unsigned removed_at_level[5];
    int plate_ready_since;
    int candidates_frame;
    int recovering;
    int drop_blocked_until;
    int second_logged, time_logged, pick_frame;
    unsigned idle_by[IDLE_KINDS];
    int same_kind, same_pot, same_count, backoff_until; /* consecutive failures of one action on one pot, across replans */
    int click_frame, click_accepted;
    char click_branch[64];
    int survey_index;
    int surveying;
    char final_action[64];
    AiCookSeatSummary summary;
} Agent;

typedef struct {
    int key;
    float x[3][HOVER_POINTS], y[3][HOVER_POINTS];
    int count[3], next[3];
    float success_x[3], success_y[3];
    int successes[3];
} HoverEntry;

static Agent agents[AI_COOK_SEATS];
static unsigned driven;
static int served_any;
static atomic_int setting;
static int8_t previous_profile[AI_COOK_SEATS] = {-1, -1, -1, -1};
static const AiCookWorld *cur;
static int camp_frames;
static unsigned camp_session;
static uint32_t camp_seed;
static AiCookFood foods[FOOD_TABLE];
static int food_first, food_count;
static void (*event_sink)(int seat, const char *event, const char *fields);
static HoverEntry hover_map[HOVER_UNITS];
static int hover_entries;
static int key_units[KEY_SLOTS], key_values[KEY_SLOTS], key_count;
static unsigned layout_signature;
static int hover_last[AI_COOK_SEATS], hover_count[AI_COOK_SEATS];
static int plate_fills[AI_COOK_SEATS], plate_linked[AI_COOK_SEATS], plate_bites[AI_COOK_SEATS], plate_eaten[AI_COOK_SEATS];
static char plate_state_name[AI_COOK_SEATS][20];
static int pot_watch_unit[AI_COOK_POTS], pot_watch_owner[AI_COOK_POTS];
static unsigned corr_next;
static int human_idle_frames[AI_COOK_SEATS];
static int camp_item_count[AI_COOK_FIRST_INGREDIENT + AI_COOK_INGREDIENT_COUNT];
static int estimated_bonus[AI_COOK_SEATS][AI_COOK_BONUS_KINDS], observed_bonus[AI_COOK_SEATS][AI_COOK_BONUS_KINDS];
static int plate_cook[AI_COOK_SEATS], plate_item[AI_COOK_SEATS], plate_variant[AI_COOK_SEATS];
static float plate_quality[AI_COOK_SEATS];
static int plate_observed[AI_COOK_SEATS];
static int removal_level = AI_COOK_BEST_LEVEL, level3_failures, level3_confirmed;
static int stir_opportunities, stir_hits;
static unsigned removed_at_level[5];
static int camp_search_frames, camp_wasted_frames, camp_inaccessible, gourmet_seat = -1, gourmet_released;
static int serve_busy_replans;
static unsigned missing_logged[AI_COOK_INGREDIENT_COUNT];
static int8_t test_profiles[AI_COOK_SEATS];
static int test_profiles_set;
static float human_last_x[AI_COOK_SEATS], human_last_y[AI_COOK_SEATS];

void ai_cooking_set_enabled(int enabled) {
    atomic_store(&setting, enabled != 0);
}

int ai_cooking_enabled(void) {
    return atomic_load(&setting);
}

void ai_cooking_set_event_sink(void (*sink)(int seat, const char *event, const char *fields)) {
    event_sink = sink;
}

void ai_cooking_set_food_table(const AiCookFood *table, int first_item, int count) {
    food_count = 0;
    if (!table || count <= 0) return;
    if (count > FOOD_TABLE) count = FOOD_TABLE;
    memcpy(foods, table, sizeof(AiCookFood) * (size_t)count);
    food_first = first_item;
    food_count = count;
}

static const AiCookFood *food_of(int item) {
    return item >= food_first && item < food_first + food_count ? &foods[item - food_first] : NULL;
}

static int level_frames(int item, int level) {
    const AiCookFood *f = food_of(item);
    return f && level >= 0 && level < 3 && f->level_frames[level] > 0 ? f->level_frames[level] : UNKNOWN_LEVEL_FRAMES;
}

typedef enum { EST_BEST, EST_EXPECTED, EST_CONSERVATIVE } EstimateMode;

/* Share of stir opportunities the companions took so far this camp, starting from a prior of 35%. */
static float stir_probability(void) {
    return (0.35f * (float)STIR_PRIOR_WEIGHT + (float)stir_hits) / (float)(STIR_PRIOR_WEIGHT + stir_opportunities);
}

/* A stirred level ends about STIR_BEST_FRAMES after it starts, an unstirred one at its table time; level 3 always runs
 * its full time. */
static int level_time(int item, int level, EstimateMode mode) {
    const int full = level_frames(item, level);
    const int stirred = full < STIR_BEST_FRAMES ? full : STIR_BEST_FRAMES;
    if (mode == EST_CONSERVATIVE) return full;
    if (mode == EST_BEST) return stirred;
    return full - (int)((float)(full - stirred) * stir_probability());
}

/* The game scales a dish by the level it is lifted at: level 3 counts fully, level 4 only 0.3 (ai_cook_level_quality), so
 * dishes are lifted at level 3 unless the game refused that. */
static int ready_frames_mode(int item, EstimateMode mode) {
    const int base = FIRST_LEVEL_FRAMES + level_time(item, 0, mode) + level_time(item, 1, mode);
    return removal_level >= AI_COOK_LEVEL_DONE ? base + level_frames(item, 2) : base;
}

static int value_of(int item) {
    const AiCookFood *f = food_of(item);
    return f ? f->value : 0;
}

int ai_cooking_is_seasoning(int item) {
    return item >= AI_COOK_FIRST_SEASONING && item <= AI_COOK_LAST_SEASONING;
}

const AiCookObject *ai_cooking_object_by_unit(const AiCookWorld *w, int unit) {
    for (int i = 0; w && unit >= 0 && i < w->object_count; ++i)
        if (w->objects[i].unit == unit) return &w->objects[i];
    return NULL;
}

const AiCookObject *ai_cooking_object_of(const AiCookWorld *w, AiCookGroup group, int index) {
    for (int i = 0; w && i < w->object_count; ++i)
        if (w->objects[i].group == group && w->objects[i].index == index) return &w->objects[i];
    return NULL;
}

static const AiCookObject *object_at(const AiCookWorld *w, uint64_t address) {
    for (int i = 0; address && i < w->object_count; ++i)
        if (w->objects[i].address == address) return &w->objects[i];
    return NULL;
}

AiCookCarry ai_cooking_seat_carry(const AiCookWorld *w, int seat, int *unit) {
    if (unit) *unit = -1;
    if (!w || seat < 0 || seat >= AI_COOK_SEATS) return AI_COOK_CARRY_NONE;
    const AiCookObject *o = object_at(w, w->seats[seat].held);
    if (!o) return AI_COOK_CARRY_NONE;
    if (o->group == AI_COOK_FOOD && o->state == AI_COOK_FOOD_HELD) {
        if (unit) *unit = o->unit;
        return ai_cooking_is_seasoning(o->item) ? AI_COOK_CARRY_SEASONING : AI_COOK_CARRY_FOOD;
    }
    if (o->group == AI_COOK_CARRIER && o->state == AI_COOK_CARRIER_CARRIED && o->linked >= 0) {
        if (unit) *unit = o->linked;
        return AI_COOK_CARRY_DISH;
    }
    return AI_COOK_CARRY_NONE;
}

static int plate_holding(const AiCookWorld *w, int food_unit) {
    for (int i = 0; food_unit >= 0 && i < w->object_count; ++i)
        if (w->objects[i].group == AI_COOK_PLATE && w->objects[i].linked == food_unit) return w->objects[i].index;
    return -1;
}

/* Serving fills the plate about 100 frames before the cookware drops its link and level: a linked cookware whose food is
 * on a plate is only waiting for its cleanup. */
AiCookPotState ai_cooking_pot_state(const AiCookWorld *w, int pot) {
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, pot);
    const AiCookObject *b = ai_cooking_object_of(w, AI_COOK_CARRIER, pot);
    if (!c) return AI_COOK_POT_UNKNOWN;
    if (c->state == AI_COOK_POT_SERVED) return AI_COOK_POT_CLEANUP_PENDING;
    if (c->state == AI_COOK_POT_LIFTED || (b && b->state == AI_COOK_CARRIER_CARRIED)) return AI_COOK_POT_DISH_OUT;
    if (c->linked < 0)
        return c->level >= 0 || (b && b->linked >= 0) ? AI_COOK_POT_CLEANUP_PENDING : AI_COOK_POT_AVAILABLE;
    if (plate_holding(w, c->linked) >= 0) return AI_COOK_POT_CLEANUP_PENDING;
    return c->level >= AI_COOK_LEVEL_DONE ? AI_COOK_POT_READY : AI_COOK_POT_IN_USE;
}

const char *ai_cooking_pot_state_name(AiCookPotState state) {
    static const char *const names[] = {"AVAILABLE", "IN_USE", "READY", "DISH_OUT", "CLEANUP_PENDING", "UNKNOWN"};
    return (unsigned)state <= AI_COOK_POT_UNKNOWN ? names[state] : "?";
}

static int pot_settled(const AiCookObject *c) {
    return c && (c->state == AI_COOK_POT_COOKING || c->state == AI_COOK_POT_HIGHLIGHTED ||
                 c->state == AI_COOK_POT_UNHIGHLIGHTED);
}

/* The station handler needs a level above 0 and offers the stir control only below level 3 (0x3816af, 0x37b603); the
 * stir itself only starts while the cookware waits in state 0, which it enters part-way through each level. */
static int stir_allowed(const AiCookWorld *w, const Dish *d) {
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, d->pot);
    return c && c->linked == d->food_unit && c->state == AI_COOK_POT_HIGHLIGHTED && c->level >= 1 && c->level < STIR_LEVEL_LIMIT &&
           ai_cooking_pot_state(w, d->pot) == AI_COOK_POT_IN_USE;
}

static int control_of(ActKind kind) {
    return kind == ACT_STIR ? AI_COOK_CONTROL_STIR : kind == ACT_REMOVE_DISH ? AI_COOK_CONTROL_REMOVE : -1;
}

/* The click point must fall inside the station's control; a margin keeps it clear of the edges. */
static int inside_control(const AiCookObject *station, int control, float x, float y) {
    const float *r = station->control[control];
    const float mx = (r[2] - r[0]) * 0.15f, my = (r[3] - r[1]) * 0.15f;
    return x >= r[0] + mx && x <= r[2] - mx && y >= r[1] + my && y <= r[3] - my;
}

static int dish_removal_level(const Dish *d) {
    return d->lift_failures >= LIFT_DISH_FAILURES ? AI_COOK_LEVEL_DONE : removal_level;
}

/* A seasoning in transit, or consumed a moment ago, leaves the cookware mid-transition; the game answers a lift then with
 * the station click only. */
static int removal_allowed(const AiCookWorld *w, const Dish *d) {
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, d->pot);
    if (!c || c->linked != d->food_unit || !pot_settled(c)) return 0;
    if (d->season_unit >= 0 || (cur && (int)cur->frame < d->season_settle_until) || (cur && (int)cur->frame < d->lift_block_until)) return 0;
    const AiCookPotState ps = ai_cooking_pot_state(w, d->pot);
    return ps == AI_COOK_POT_READY || (ps == AI_COOK_POT_IN_USE && c->level >= dish_removal_level(d));
}

static int ingredient_free(const AiCookObject *o) {
    return o && o->group == AI_COOK_FOOD && o->unit >= 0 &&
           (o->state == AI_COOK_IDLE || o->state == AI_COOK_FOOD_HOVERED || o->state == AI_COOK_FOOD_UNHOVERED);
}

static int seat_present(const AiCookWorld *w, int seat) {
    return w->seats[seat].kind == AI_COOK_SEAT_HUMAN || w->seats[seat].kind == AI_COOK_SEAT_AI;
}

static int human_hovers(const AiCookWorld *w, int unit) {
    for (int seat = 0; unit >= 0 && seat < AI_COOK_SEATS; ++seat)
        if (w->seats[seat].kind == AI_COOK_SEAT_HUMAN && w->seats[seat].hover_unit == unit) return 1;
    return 0;
}

static int context_index(AiCookCarry carry) {
    return carry == AI_COOK_CARRY_DISH ? 2 : carry == AI_COOK_CARRY_NONE ? 0 : 1;
}

/* Plates and cookware are cached by seat and pot index so a point outlives the unit ids of one camp. */
static int key_of(int unit) {
    for (int i = 0; i < key_count; ++i)
        if (key_units[i] == unit) return key_values[i];
    return unit;
}

static void refresh_keys(const AiCookWorld *w) {
    key_count = 0;
    for (int i = 0; i < w->object_count && key_count < KEY_SLOTS; ++i) {
        const AiCookObject *o = &w->objects[i];
        if (o->unit < 0 || (o->group != AI_COOK_PLATE && o->group != AI_COOK_COOKWARE)) continue;
        key_units[key_count] = o->unit;
        key_values[key_count++] = (o->group == AI_COOK_PLATE ? KEY_PLATE : KEY_COOKWARE) + o->index;
    }
}

static HoverEntry *hover_entry(int key, int create) {
    for (int i = 0; i < hover_entries; ++i)
        if (hover_map[i].key == key) return &hover_map[i];
    if (!create || hover_entries >= HOVER_UNITS) return NULL;
    HoverEntry *e = &hover_map[hover_entries++];
    memset(e, 0, sizeof(*e));
    e->key = key;
    return e;
}

void ai_cooking_forget_hover(void) {
    hover_entries = key_count = 0;
    layout_signature = 0;
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) hover_last[seat] = -1, hover_count[seat] = 0;
}

/* A point is only reused in the same camp with the same seats present; unit-keyed entries never outlive a camp. */
static void cache_begin(const AiCookWorld *w, const char *camp) {
    unsigned signature = camp && camp[0] ? (unsigned)camp[0] << 8 : 0;
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) signature |= (unsigned)(seat_present(w, seat) != 0) << seat;
    signature |= 0x10000u;
    const int same = signature == layout_signature;
    layout_signature = signature;
    int kept = 0;
    for (int i = 0; i < hover_entries; ++i)
        if (same && hover_map[i].key >= KEY_PLATE) hover_map[kept++] = hover_map[i];
    hover_entries = kept;
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) hover_last[seat] = -1, hover_count[seat] = 0;
    refresh_keys(w);
}

/* An ingredient is hovered near its touch point; a hover reported far from it is a stale word or a spawn at the origin. */
static int food_point_plausible(const AiCookObject *food, float x, float y) {
    return food->positioned && hypotf(x - food->touch_x, y - food->touch_y) <= FOOD_HIT_RADIUS;
}

/* The manager's hover word follows the cursor by a frame or so; only a hover that held for a few frames is kept. */
void ai_cooking_learn_hover(const AiCookWorld *w) {
    refresh_keys(w);
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        const AiCookSeat *s = &w->seats[seat];
        const int unit = s->has_cursor ? s->hover_unit : -1;
        hover_count[seat] = unit == hover_last[seat] ? hover_count[seat] + 1 : 0;
        hover_last[seat] = unit;
        if (unit < 0 || hover_count[seat] < HOVER_STABLE) continue;
        const AiCookObject *target = ai_cooking_object_by_unit(w, unit);
        if (target && target->group == AI_COOK_FOOD && !food_point_plausible(target, s->x, s->y)) continue;
        HoverEntry *e = hover_entry(key_of(unit), 1);
        if (!e) continue;
        const int c = context_index(ai_cooking_seat_carry(w, seat, NULL));
        int near = 0;
        for (int i = 0; i < e->count[c] && !near; ++i) near = hypotf(e->x[c][i] - s->x, e->y[c][i] - s->y) < 10.0f;
        if (near) continue;
        e->x[c][e->next[c]] = s->x;
        e->y[c][e->next[c]] = s->y;
        e->next[c] = (e->next[c] + 1) % HOVER_POINTS;
        if (e->count[c] < HOVER_POINTS) ++e->count[c];
    }
}

static void remember_success(int unit, AiCookCarry context, float x, float y) {
    HoverEntry *e = hover_entry(key_of(unit), 1);
    const int c = context_index(context);
    if (!e) return;
    e->success_x[c] = x;
    e->success_y[c] = y;
    ++e->successes[c];
}

/* A point the cursor reached without the native hover naming the unit is dropped, so it is not aimed at again. */
static void distrust_point(int unit, float x, float y) {
    HoverEntry *e = hover_entry(key_of(unit), 0);
    if (!e) return;
    for (int c = 0; c < 3; ++c) {
        int kept = 0;
        for (int i = 0; i < e->count[c]; ++i) {
            if (hypotf(e->x[c][i] - x, e->y[c][i] - y) < 14.0f) continue;
            e->x[c][kept] = e->x[c][i];
            e->y[c][kept] = e->y[c][i];
            ++kept;
        }
        e->count[c] = kept;
        e->next[c] = kept % HOVER_POINTS;
        if (e->successes[c] && hypotf(e->success_x[c] - x, e->success_y[c] - y) < 14.0f) e->successes[c] = 0;
    }
}

/* How far a point is from the nearest point another plate or cookware was seen at; edge points have little. */
static float clearance(const HoverEntry *own, int c, float x, float y) {
    const int group = own->key / 1000;
    float best = 1e9f;
    for (int i = 0; group > 0 && i < hover_entries; ++i) {
        const HoverEntry *o = &hover_map[i];
        if (o == own || o->key / 1000 != group) continue;
        for (int k = 0; k < o->count[c]; ++k) {
            const float d = hypotf(o->x[c][k] - x, o->y[c][k] - y);
            if (d < best) best = d;
        }
    }
    return best;
}

static int best_in_context(const HoverEntry *e, int c, float *x, float *y) {
    if (e->successes[c]) {
        *x = e->success_x[c];
        *y = e->success_y[c];
        return 1;
    }
    if (!e->count[c]) return 0;
    float sx = 0, sy = 0;
    for (int i = 0; i < e->count[c]; ++i) sx += e->x[c][i], sy += e->y[c][i];
    sx /= (float)e->count[c];
    sy /= (float)e->count[c];
    int best = 0;
    float best_score = -1e9f;
    for (int i = 0; i < e->count[c]; ++i) {
        int own = 0;
        for (int k = 0; k < e->count[c]; ++k) own += hypotf(e->x[c][k] - e->x[c][i], e->y[c][k] - e->y[c][i]) < 60.0f;
        const float edge = clearance(e, c, e->x[c][i], e->y[c][i]);
        const float score = (edge < CLEAR_CAP ? edge : CLEAR_CAP) + (float)(own < 5 ? own : 5) * 12.0f -
                            hypotf(e->x[c][i] - sx, e->y[c][i] - sy);
        if (score > best_score) best_score = score, best = i;
    }
    *x = e->x[c][best];
    *y = e->y[c][best];
    return 1;
}

/* `cross` is set when the point was learned in another carry context (plates only: a dish hovers the same region as
 * an eater's empty cursor). */
static int best_point(int unit, AiCookCarry context, float *x, float *y, int *cross) {
    const HoverEntry *e = hover_entry(key_of(unit), 0);
    const int c = context_index(context);
    if (cross) *cross = 0;
    if (!e) return 0;
    if (best_in_context(e, c, x, y)) return 1;
    if (e->key / 1000 != KEY_PLATE / 1000 || c == 1) return 0;
    if (cross) *cross = 1;
    return best_in_context(e, c == 2 ? 0 : 2, x, y);
}

int ai_cooking_learned_point(int unit, AiCookCarry context, float *x, float *y) {
    return best_point(unit, context, x, y, NULL);
}

static uint32_t next_random(Agent *a) {
    a->rng ^= a->rng << 13;
    a->rng ^= a->rng >> 17;
    a->rng ^= a->rng << 5;
    return a->rng;
}

static int random_between(Agent *a, int low, int high) {
    if (high <= low) return low;
    return low + (int)(next_random(a) % (uint32_t)(high - low + 1));
}

static int chance(Agent *a, int percent) {
    return percent > 0 && random_between(a, 0, 99) < percent;
}

typedef struct {
    char text[2800];
    size_t n;
} Json;

static void jadd(Json *j, const char *key, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void emit(int seat, const char *name, Json *j, const char *fmt, ...) __attribute__((format(printf, 4, 5)));

static void jadd(Json *j, const char *key, const char *fmt, ...) {
    if (j->n >= sizeof(j->text) - 8) return;
    int k = snprintf(j->text + j->n, sizeof(j->text) - j->n, "%s\"%s\":", j->n ? "," : "", key);
    if (k <= 0 || (size_t)k >= sizeof(j->text) - j->n) return;
    va_list args;
    va_start(args, fmt);
    const int v = vsnprintf(j->text + j->n + (size_t)k, sizeof(j->text) - j->n - (size_t)k, fmt, args);
    va_end(args);
    if (v < 0 || (size_t)(k + v) >= sizeof(j->text) - j->n) {
        j->text[j->n] = 0;
        return;
    }
    j->n += (size_t)(k + v);
}

static void jstr(Json *j, const char *key, const char *value) {
    char safe[300];
    size_t n = 0;
    for (const char *c = value ? value : ""; *c && n + 2 < sizeof(safe); ++c)
        safe[n++] = *c == '"' || *c == '\\' || (unsigned char)*c < 0x20 ? '\'' : *c;
    safe[n] = 0;
    jadd(j, key, "\"%s\"", safe);
}

static void jbonus(Json *j, const char *key, const int *values, int divisor) {
    jadd(j, key, "[%d,%d,%d,%d]", values[0] / divisor, values[1] / divisor, values[2] / divisor, values[3] / divisor);
}

static const char *class_name(int klass) {
    static const char *const names[] = {"fighter", "amazon", "elf", "dwarf", "sorceress", "wizard"};
    return klass >= 0 && klass < 6 ? names[klass] : "unknown";
}

static const char *step_name(const Agent *a) {
    if (!a->profile || a->pc < 0 || a->pc >= a->profile->step_count) return "-";
    return ai_cook_op_name(a->profile->steps[a->pc].op);
}

static void emit(int seat, const char *name, Json *j, const char *fmt, ...) {
    const Agent *a = &agents[seat];
    Json all = {0};
    int carry_unit = -1;
    const AiCookCarry carry = cur ? ai_cooking_seat_carry(cur, seat, &carry_unit) : AI_COOK_CARRY_NONE;
    jadd(&all, "actor_kind", "\"%s\"", "CPU");
    jadd(&all, "profile", "%d", a->profile_id + 1);
    jstr(&all, "flow", a->profile ? a->profile->name : "-");
    jadd(&all, "step_index", "%d", a->pc);
    jstr(&all, "flow_step", step_name(a));
    jadd(&all, "cycle", "%u", a->summary.cycles_started);
    jstr(&all, "action", kActNames[a->act.kind]);
    jstr(&all, "phase", kPhaseNames[a->act.phase]);
    jstr(&all, "carry", kCarryNames[carry]);
    jadd(&all, "carry_unit", "%d", carry_unit);
    if (a->act.corr) jadd(&all, "action_corr", "\"a%u\"", a->act.corr);
    if (j && j->n && all.n + j->n + 2 < sizeof(all.text)) {
        all.text[all.n++] = ',';
        memcpy(all.text + all.n, j->text, j->n + 1);
        all.n += j->n;
    }
    if (event_sink) event_sink(seat, name, all.text);
    if (!fmt) return;
    char text[400];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    const int left = cur ? cur->frames_left : 0;
    int elapsed = camp_frames - left;
    if (elapsed < 0) elapsed = 0;
    const AiCookSeat *s = cur ? &cur->seats[seat] : NULL;
    printf(LOG "[%02d:%02d] Seat %d %s Flow %d %s | %s | %s %s | rem %.1fs cursor (%.0f,%.0f) hover %d carry %s %d\n",
           elapsed / FPS / 60, elapsed / FPS % 60, seat, s ? class_name(s->klass) : "?", a->profile_id + 1,
           a->profile ? a->profile->name : "-", step_name(a), name, text, left / (double)FPS, s ? s->x : 0.0f,
           s ? s->y : 0.0f, s ? s->hover_unit : -1, kCarryNames[carry], carry_unit);
}

static void blocked(Agent *a, int seat, const char *why) {
    const int same = !strcmp(a->blocker_text, why ? why : "");
    snprintf(a->blocker_text, sizeof(a->blocker_text), "%s", why ? why : "");
    a->blocker = a->blocker_text;
    if (same && a->now - a->blocker_frame < WAIT_LOG_FRAMES) return;
    a->blocker_frame = a->now;
    Json j = {0};
    jstr(&j, "reason", a->blocker_text);
    jadd(&j, "changed", "%d", !same);
    emit(seat, "WAIT", &j, "%s", a->blocker_text);
}

void ai_cooking_native_click(int seat, AiCookGroup group, int index, const char *branch, int accepted, float x, float y) {
    if (seat < 0 || seat >= AI_COOK_SEATS) return;
    Agent *a = &agents[seat];
    const int station = group == AI_COOK_STATION;
    Json j = {0};
    jstr(&j, "handler", station ? "station 0x3815a0" : "plate 0x389a50");
    jadd(&j, "object_index", "%d", index);
    jstr(&j, "branch", branch);
    jadd(&j, "predicted_accept", "%d", accepted);
    jadd(&j, "click_point", "[%.1f,%.1f]", x, y);
    if (!a->profile) {
        if (event_sink) event_sink(seat, station ? "STATION_HANDLER_ENTERED" : "PLATE_HANDLER_ENTERED", j.text);
        return;
    }
    a->click_frame = a->now;
    a->click_accepted = accepted;
    snprintf(a->click_branch, sizeof(a->click_branch), "%s", branch ? branch : "");
    ++a->summary.handler_entered;
    emit(seat, station ? "STATION_HANDLER_ENTERED" : "PLATE_HANDLER_ENTERED", &j, NULL);
    if (!accepted) {
        ++a->summary.handler_rejected;
        emit(seat, station ? "STATION_HANDLER_REJECTED" : "PLATE_HANDLER_REJECTED", &j, "%s handler %d returned without a command: %s",
             station ? "station" : "plate", index, branch);
        return;
    }
}

/* The handler only predicts a command; these count what the game actually dispatched afterwards. */
void ai_cooking_native_message(int seat, int sub, int mode, int target) {
    if (seat < 0 || seat >= AI_COOK_SEATS || !agents[seat].profile) return;
    Agent *a = &agents[seat];
    const int recent = a->now - a->click_frame <= 4 && a->click_accepted;
    const char *event = NULL;
    if (sub == 14 && recent && !strcmp(a->click_branch, "STIR")) event = "STIR_COMMAND_GENERATED", ++a->summary.stir_commands;
    else if (sub == 14 && recent && !strcmp(a->click_branch, "REMOVE")) event = "REMOVE_COMMAND_GENERATED", ++a->summary.remove_commands;
    else if (sub == 4 && mode == 2) event = "STIR_COMMAND_ACCEPTED", ++a->summary.stir_dispatched;
    else if (sub == 5 && mode == 1) event = "REMOVE_COMMAND_ACCEPTED", ++a->summary.remove_dispatched;
    else if (sub == 6 && mode == 2) event = "SERVE_COMMAND_GENERATED", ++a->summary.serve_commands;
    else if (sub == 8) event = "EAT_COMMAND_GENERATED", ++a->summary.eat_commands;
    if (!event) return;
    Json j = {0};
    jadd(&j, "sub", "%d", sub);
    jadd(&j, "mode", "%d", mode);
    jadd(&j, "target_unit", "%d", target);
    jadd(&j, "frames_since_click", "%d", a->now - a->click_frame);
    if (sub == 8) jstr(&j, "note", "the game's own eating request, repeated every 16 frames while the plate holds food; a bite follows every fourth request");
    emit(seat, event, &j, "native %s (sub %d mode %d, target %d)", event, sub, mode, target);
}

/* A target the cursor could not reach stays unavailable to this companion for a growing time, across replans and flow
 * restarts, until the game changes the object: someone holds it, it moves or it is gone. */
static void mark_inaccessible(int seat, int unit, const char *reason, int wasted) {
    Agent *a = &agents[seat];
    int slot = 0;
    for (int i = 0; i < FAULT_SLOTS; ++i) {
        if (a->fault[i].unit == unit && a->fault[i].strikes > 0) {
            slot = i;
            break;
        }
        if (a->fault[i].until < a->fault[slot].until) slot = i;
    }
    TargetFault *f = &a->fault[slot];
    if (f->unit != unit || f->strikes == 0) memset(f, 0, sizeof(*f));
    const AiCookObject *o = cur ? ai_cooking_object_by_unit(cur, unit) : NULL;
    f->unit = unit;
    ++f->strikes;
    f->wasted += wasted;
    int span = AVOID_FRAMES << (f->strikes > 3 ? 3 : f->strikes - 1);
    if (span > FAULT_MAX_FRAMES) span = FAULT_MAX_FRAMES;
    f->until = a->now + span;
    f->x = o ? o->touch_x : 0.0f;
    f->y = o ? o->touch_y : 0.0f;
    a->last_fault_unit = unit;
    ++a->inaccessible_marks;
    ++camp_inaccessible;
    Json j = {0};
    jadd(&j, "unit", "%d", unit);
    jadd(&j, "item", "%d", o ? o->item : -1);
    jadd(&j, "strikes", "%d", f->strikes);
    jadd(&j, "frames_wasted_on_object", "%d", f->wasted);
    jadd(&j, "unavailable_frames", "%d", f->until - a->now);
    jstr(&j, "reason", reason);
    emit(seat, "TARGET_TEMPORARILY_INACCESSIBLE", &j, "unit %d marked inaccessible for %d frames (strike %d): %s", unit,
         f->until - a->now, f->strikes, reason);
    char list[360];
    size_t n = 0;
    list[0] = 0;
    for (int i = 0; i < FAULT_SLOTS && n < sizeof(list) - 70; ++i) {
        const TargetFault *g = &a->fault[i];
        if (g->strikes > 0 && a->now < g->until)
            n += (size_t)snprintf(list + n, sizeof(list) - n, "%s{\"unit\":%d,\"strikes\":%d,\"wasted\":%d,\"left\":%d}", n ? "," : "", g->unit,
                                  g->strikes, g->wasted, g->until - a->now);
    }
    Json h = {0};
    jadd(&h, "active", "[%s]", list);
    jadd(&h, "marks_this_camp", "%d", a->inaccessible_marks);
    jadd(&h, "wasted_frames_this_camp", "%d", a->wasted_frames);
    emit(seat, "TARGET_REJECTION_HISTORY", &h, NULL);
}

static int avoided(const Agent *a, int unit) {
    for (int i = 0; i < FAULT_SLOTS; ++i)
        if (a->fault[i].unit == unit && a->fault[i].strikes > 0 && a->now < a->fault[i].until) return 1;
    return 0;
}

/* The game changing an object is the only early reconsideration: it was taken, it moved, or it is gone. */
static void refresh_faults(const AiCookWorld *w, Agent *a) {
    for (int i = 0; i < FAULT_SLOTS; ++i) {
        TargetFault *f = &a->fault[i];
        if (f->strikes <= 0 || a->now >= f->until) continue;
        const AiCookObject *o = ai_cooking_object_by_unit(w, f->unit);
        if (!o || (o->group == AI_COOK_FOOD && o->state == AI_COOK_FOOD_HELD) || (o->positioned && f->x != 0.0f && hypotf(o->touch_x - f->x, o->touch_y - f->y) > 12.0f))
            f->until = a->now;
    }
}

static int backed_off(const Agent *a, ActKind kind, int key) {
    return a->same_kind == (int)kind && a->same_pot == key && a->now < a->backoff_until;
}

static int unit_claimed_by_other(int self, int unit) {
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        const Agent *o = &agents[seat];
        if (seat == self || !o->profile) continue;
        if (o->act.kind != ACT_NONE && o->act.target_unit == unit) return seat;
        for (int s = 0; s < SLOTS; ++s)
            if (o->planned_unit[s] == unit) return seat;
    }
    return -1;
}

static int pot_claimed_by_other(int self, int pot) {
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        const Agent *o = &agents[seat];
        if (seat == self || !o->profile) continue;
        for (int s = 0; s < SLOTS; ++s)
            if (o->reserved_pot[s] == pot || (o->dish[s].phase != DISH_NONE && o->dish[s].pot == pot)) return seat;
    }
    return -1;
}

static int plate_claimed_by_other(int self, int plate) {
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat)
        if (seat != self && agents[seat].profile && agents[seat].planned_recipient == plate &&
            (agents[seat].act.kind == ACT_SERVE_DISH ||
             ai_cooking_seat_carry(cur, seat, NULL) == AI_COOK_CARRY_DISH))
            return seat;
    return -1;
}

static int active_dishes(const Agent *a) {
    int n = 0;
    for (int s = 0; s < SLOTS; ++s) n += a->dish[s].phase >= DISH_COOKING && a->dish[s].phase <= DISH_SERVING_REQUESTED;
    return n;
}

static int dish_active(const Dish *d) {
    return d->phase >= DISH_COOKING && d->phase <= DISH_SERVING_REQUESTED;
}

static int dish_remaining_mode(const Dish *d, EstimateMode mode) {
    if (!dish_active(d) || d->level >= removal_level) return 0;
    const int since = cur ? (int)cur->frame - d->level_frame : 0;
    int left = d->level <= 0 ? FIRST_LEVEL_FRAMES - since : 0;
    for (int l = d->level < 1 ? 1 : d->level; l < removal_level; ++l) {
        const int frames = l == 3 ? level_frames(d->item, 2) : level_time(d->item, l - 1, mode);
        left += frames - (l == d->level ? since : 0);
    }
    return left > 0 ? left : 0;
}

static int dish_remaining(const Dish *d) {
    return dish_remaining_mode(d, d->can_stir ? EST_EXPECTED : EST_CONSERVATIVE);
}

static int late(const Agent *a) {
    return cur->frames_left * 100 < camp_frames * a->profile->late_percent;
}

static int stirs_in_flow(const Agent *a) {
    for (int i = 0; i < a->profile->step_count; ++i)
        if (a->profile->steps[i].flags & AI_COOK_STEP_STIRS) return 1;
    return 0;
}

static int new_dish_frames_mode(const Agent *a, int item, EstimateMode mode) {
    return PICK_PLACE_FRAMES + ready_frames_mode(item, stirs_in_flow(a) ? mode : EST_CONSERVATIVE) + REMOVE_FRAMES + SERVE_FRAMES;
}

static int new_dish_frames(const Agent *a, int item) {
    return new_dish_frames_mode(a, item, EST_EXPECTED);
}

/* What a new dish must fit into: the expected time, a third of the way towards the unstirred one. */
static int new_dish_safe_frames(const Agent *a, int item) {
    const int expected = new_dish_frames_mode(a, item, EST_EXPECTED);
    return expected + (new_dish_frames_mode(a, item, EST_CONSERVATIVE) - expected) / 3;
}

static float distance_to(const AiCookSeat *s, float x, float y) {
    return hypotf(x - s->x, y - s->y);
}

static void set_dish_phase(int seat, int slot, DishPhase phase, const char *evidence) {
    Agent *a = &agents[seat];
    Dish *d = &a->dish[slot];
    if (d->phase == phase) return;
    if (phase == DISH_READY_FOR_REMOVAL && d->phase == DISH_COOKING) {
        Json t = {0};
        jadd(&t, "item", "%d", d->item);
        jadd(&t, "stirs", "%d", d->stirs);
        jadd(&t, "estimated_ready_frames", "%d", d->est_ready);
        jadd(&t, "actual_ready_frames", "%d", (int)cur->frame - d->placed_frame);
        emit(seat, "DISH_TIMING", &t, "dish %d ready after %d frames (estimated %d, %d stirs)", d->food_unit,
             (int)cur->frame - d->placed_frame, d->est_ready, d->stirs);
    }
    Json j = {0};
    jadd(&j, "slot", "%d", slot);
    jadd(&j, "pot", "%d", d->pot);
    jadd(&j, "food_unit", "%d", d->food_unit);
    jadd(&j, "item", "%d", d->item);
    jstr(&j, "from", kDishNames[d->phase]);
    jstr(&j, "to", kDishNames[phase]);
    jadd(&j, "level", "%d", d->level);
    jadd(&j, "cookware_owner", "%d", seat);
    jadd(&j, "recipient_seat", "%d", d->recipient);
    jstr(&j, "evidence", evidence);
    d->phase = phase;
    emit(seat, "DISH_STATE", &j, "dish %d (item %d) in cookware %d: %s (%s)", d->food_unit, d->item, d->pot,
         kDishNames[phase], evidence);
}

static void release_slot(Agent *a, int slot) {
    memset(&a->dish[slot], 0, sizeof(Dish));
    a->dish[slot].pot = a->dish[slot].food_unit = a->dish[slot].season_unit = a->dish[slot].recipient = -1;
    if (a->bound_closest == slot) a->bound_closest = -1;
}

static void record_served(const AiCookWorld *w, int seat, const Dish *d, int recipient);

/* Frames until the dish stops being perfect: the rest of the way to level 3 (stirs assumed taken, the soonest case) plus
 * the level-3 time less a safety margin. */
static int dish_deadline(const Dish *d) {
    if (!cur || d->level >= AI_COOK_LEVEL_DONE) return 0;
    if (d->level == AI_COOK_BEST_LEVEL) return level_frames(d->item, 2) - LEVEL3_SAFETY_FRAMES - ((int)cur->frame - d->level_frame);
    return dish_remaining_mode(d, EST_BEST) + level_frames(d->item, 2) - LEVEL3_SAFETY_FRAMES;
}

static const AiCookObject *nearest_seasoning(const AiCookWorld *w, int seat, const Dish *d) {
    const AiCookObject *best = NULL;
    float best_distance = 1e9f;
    for (int i = 0; i < w->object_count; ++i) {
        const AiCookObject *o = &w->objects[i];
        if (o->group != AI_COOK_FOOD || !ai_cooking_is_seasoning(o->item) || !ingredient_free(o) || !o->positioned) continue;
        if (d->season_mask >> (o->item - AI_COOK_FIRST_SEASONING) & 1u) continue;
        if (unit_claimed_by_other(seat, o->unit) >= 0 || human_hovers(w, o->unit) || avoided(&agents[seat], o->unit)) continue;
        const float distance = distance_to(&w->seats[seat], o->touch_x, o->touch_y);
        if (distance < best_distance) best_distance = distance, best = o;
    }
    return best;
}

static float station_distance(const AiCookWorld *w, int pot, float x, float y) {
    const AiCookObject *st = ai_cooking_object_of(w, AI_COOK_STATION, pot);
    return st && st->positioned ? hypotf(st->touch_x - x, st->touch_y - y) + 150.0f : 400.0f;
}

/* Walking to the seasoning, picking it up, walking to the cookware, having it accepted and waiting for the cookware to
 * consume it and settle: the dish cannot be lifted before. */
static int season_cycle_frames(const AiCookWorld *w, int seat, const Dish *d, const AiCookObject *o) {
    const float there = o ? distance_to(&w->seats[seat], o->touch_x, o->touch_y) : 300.0f;
    const float back = o ? station_distance(w, d->pot, o->touch_x, o->touch_y) : 400.0f;
    return SEASON_PICK_FRAMES + (int)((there + back) / (float)SEASON_SPEED) + SEASON_APPLY_FRAMES + SEASON_CONSUME_FRAMES;
}

/* The part of that cycle left once the seasoning is in hand. */
static int season_apply_frames(const AiCookWorld *w, int seat, const Dish *d) {
    return (int)(station_distance(w, d->pot, w->seats[seat].x, w->seats[seat].y) / (float)SEASON_SPEED) + SEASON_APPLY_FRAMES +
           SEASON_CONSUME_FRAMES;
}

/* An optional seasoning must be finished before the dish stops being perfect and still leave time to lift and serve it. */
static int season_time_ok(const AiCookWorld *w, const Agent *a, const Dish *d, int need) {
    if (w->frames_left < a->profile->season_min_frames || late(a) || d->level >= AI_COOK_LEVEL_DONE) return 0;
    if (d->level >= AI_COOK_BEST_LEVEL && removal_level >= AI_COOK_LEVEL_DONE) return 0;
    if (dish_remaining(d) + need + REMOVE_FRAMES + SERVE_FRAMES > w->frames_left) return 0;
    return need <= dish_deadline(d);
}

static void skip_seasoning_for_quality(const AiCookWorld *w, int seat, Dish *d, int need) {
    if (d->seasoning_skipped) return;
    d->seasoning_skipped = 1;
    Json j = {0};
    jadd(&j, "item", "%d", d->item);
    jadd(&j, "level", "%d", d->level);
    jadd(&j, "needed_frames", "%d", need);
    jadd(&j, "window_left_frames", "%d", dish_deadline(d));
    jadd(&j, "seasonings_applied", "%d", d->seasonings);
    jadd(&j, "seasonings_planned", "%d", d->seasonings_wanted);
    jadd(&j, "frames_left", "%d", w->frames_left);
    emit(seat, "SEASONING_SKIPPED_FOR_QUALITY", &j, "optional seasoning skipped: it needs %d frames and the dish has %d before it overcooks",
         need, dish_deadline(d));
    d->seasonings_wanted = d->seasonings;
}

/* A dish at level 3 is perfect for a while: it stays in the cookware while one more seasoning still fits. */
static int hold_for_seasoning(const AiCookWorld *w, int seat, Dish *d) {
    const Agent *a = &agents[seat];
    if (d->level != AI_COOK_BEST_LEVEL || removal_level >= AI_COOK_LEVEL_DONE || dish_deadline(d) <= 0) return 0;
    if (d->season_unit >= 0) return 1;
    if (ai_cooking_seat_carry(w, seat, NULL) == AI_COOK_CARRY_SEASONING) return season_apply_frames(w, seat, d) <= dish_deadline(d);
    if (d->seasonings >= d->seasonings_wanted || a->now < d->season_block_until) return 0;
    const AiCookObject *o = nearest_seasoning(w, seat, d);
    if (!o) return 0;
    const int need = season_cycle_frames(w, seat, d, o);
    if (season_time_ok(w, a, d, need)) return 1;
    skip_seasoning_for_quality(w, seat, d, need);
    return 0;
}

/* The next seasoning for a cooking dish, or NULL when none is wanted, obtainable or fits in time. */
static const AiCookObject *seasoning_candidate(const AiCookWorld *w, int seat, Dish *d) {
    const Agent *a = &agents[seat];
    if (d->phase != DISH_COOKING || d->season_unit >= 0 || d->seasonings >= d->seasonings_wanted || a->now < d->season_block_until) return NULL;
    const AiCookObject *o = nearest_seasoning(w, seat, d);
    if (!o) return NULL;
    const int need = season_cycle_frames(w, seat, d, o);
    if (season_time_ok(w, a, d, need)) return o;
    if (d->level >= AI_COOK_BEST_LEVEL) skip_seasoning_for_quality(w, seat, d, need);
    return NULL;
}

/* A stirrable level ended: whether this companion took its stir feeds the completion estimate; a window that stayed open
 * without a stir is reported with what the companion was doing instead. */
static void level_changed(const AiCookWorld *w, int seat, int slot, int from, int to) {
    Agent *a = &agents[seat];
    Dish *d = &a->dish[slot];
    if (from >= 1 && from <= 2 && to == from + 1 && d->can_stir) {
        const int stirred = d->stirred_levels >> from & 1;
        ++stir_opportunities;
        stir_hits += stirred;
        if (!stirred && d->window_level == from && d->window_open_frames > 0) {
            const AiCookObject *station = ai_cooking_object_of(w, AI_COOK_STATION, d->pot);
            Json j = {0};
            jadd(&j, "level", "%d", from);
            jadd(&j, "window_open_frames", "%d", d->window_open_frames);
            jstr(&j, "doing", a->act.kind != ACT_NONE ? kActNames[a->act.kind] : a->blocker ? a->blocker : "waiting");
            jstr(&j, "flow_step", step_name(a));
            jadd(&j, "distance_to_station", "%.0f", station && station->positioned ? (double)distance_to(&w->seats[seat], station->touch_x, station->touch_y) : -1.0);
            emit(seat, "STIR_WINDOW_MISSED", &j, "level %d of dish %d ended with the stir window open %d frames and no stir", from, d->food_unit,
                 d->window_open_frames);
        }
        d->window_open_frames = 0;
    }
    if (to == AI_COOK_BEST_LEVEL) {
        d->level3_frame = (int)w->frame;
        Json j = {0};
        jstr(&j, "phase", "level3_reached");
        jadd(&j, "item", "%d", d->item);
        jadd(&j, "level3_frames", "%d", level_frames(d->item, 2));
        jadd(&j, "safety_frames", "%d", LEVEL3_SAFETY_FRAMES);
        jadd(&j, "seasoning_pending", "%d", d->season_unit >= 0 || ai_cooking_seat_carry(w, seat, NULL) == AI_COOK_CARRY_SEASONING);
        jadd(&j, "seasonings_applied", "%d", d->seasonings);
        emit(seat, "OPTIMAL_REMOVAL_WINDOW", &j, NULL);
    }
}

static void sync_dish(const AiCookWorld *w, int seat, int slot) {
    Agent *a = &agents[seat];
    Dish *d = &a->dish[slot];
    if (d->phase == DISH_NONE) return;
    if (d->food_unit < 0) {
        release_slot(a, slot);
        return;
    }
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, d->pot);
    if (d->season_unit >= 0) {
        const AiCookObject *s = ai_cooking_object_by_unit(w, d->season_unit);
        Json j = {0};
        jadd(&j, "slot", "%d", slot);
        jadd(&j, "pot", "%d", d->pot);
        jadd(&j, "seasoning_unit", "%d", d->season_unit);
        if (!s) {
            ++d->seasonings;
            ++a->summary.seasonings_accepted;
            const int type = d->season_item - AI_COOK_FIRST_SEASONING;
            const unsigned before = d->season_mask;
            if (type >= 0 && type < AI_COOK_SEASONING_TYPES) {
                d->season_mask |= 1u << type;
                ++a->recipes.seasonings_accepted_by_type[type];
            }
            jstr(&j, "evidence", "the released seasoning object was removed by the game");
            d->season_settle_until = (int)w->frame + SEASON_SETTLE_FRAMES;
            emit(seat, "SEASONING_APPLIED", &j, "seasoning %d accepted by cookware %d (seasoning object consumed)",
                 d->season_unit, d->pot);
            Json k = {0};
            jadd(&k, "pot", "%d", d->pot);
            jadd(&k, "item", "%d", d->item);
            jstr(&k, "seasoning", ai_cook_seasoning_name(d->season_item));
            jadd(&k, "applied_mask_before", "%u", before);
            jadd(&k, "applied_mask_after", "%u", d->season_mask);
            jadd(&k, "new_type", "%d", d->season_mask != before);
            jadd(&k, "expected_quality", "%.2f", (double)ai_cook_quality(food_of(d->item), AI_COOK_BEST_LEVEL, d->season_mask));
            jstr(&k, "evidence", "the game consumed the released seasoning object");
            emit(seat, "SEASONING_ACCEPTED", &k, "%s accepted by cookware %d (%s)", ai_cook_seasoning_name(d->season_item), d->pot,
                 d->season_mask != before ? "new distinct seasoning" : "already applied, no extra effect");
            d->season_unit = -1;
        } else if (s->state != AI_COOK_FOOD_RELEASED || (int)w->frame - d->season_frame > SEASON_ACCEPT_FRAMES) {
            jadd(&j, "state", "%d", s->state);
            jstr(&j, "evidence", "the seasoning stayed or returned instead of being consumed");
            emit(seat, "SEASONING_REJECTED", &j, "seasoning %d not accepted (state %d)", d->season_unit, s->state);
            d->seasonings_wanted = d->seasonings;
            d->season_unit = -1;
        }
    }
    if (c && c->linked == d->food_unit && c->level != d->level) {
        const int from = d->level;
        d->level = c->level;
        d->level_frame = (int)w->frame;
        level_changed(w, seat, slot, from, d->level);
    }
    if (d->phase == DISH_COOKING && stir_allowed(w, d)) {
        if (d->window_level != d->level) d->window_level = d->level, d->window_open_frames = 0;
        ++d->window_open_frames;
    }
    const int plate = plate_holding(w, d->food_unit);
    int carried_unit = -1;
    const AiCookCarry carry = ai_cooking_seat_carry(w, seat, &carried_unit);
    if (plate >= 0) {
        if (d->phase < DISH_PLATE_FILLED) {
            d->recipient = plate;
            if (d->phase == DISH_SERVING_REQUESTED) record_served(w, seat, d, plate);
            set_dish_phase(seat, slot, DISH_PLATE_FILLED,
                           d->phase == DISH_SERVING_REQUESTED ? "plate links the food" : "plate links the food (served by another cursor)");
        }
        const AiCookPotState ps = ai_cooking_pot_state(w, d->pot);
        if (ps == AI_COOK_POT_CLEANUP_PENDING) {
            pot_watch_unit[d->pot] = d->food_unit;
            pot_watch_owner[d->pot] = seat;
            set_dish_phase(seat, slot, DISH_COOKWARE_CLEANUP_PENDING, "cookware still holds its link or level");
        }
        release_slot(a, slot);
        return;
    }
    if (carry == AI_COOK_CARRY_DISH && carried_unit == d->food_unit) {
        if (d->phase < DISH_CARRIED) set_dish_phase(seat, slot, DISH_CARRIED, "own held interface is the carrier linked to the food");
        return;
    }
    if (!c || (c->linked != d->food_unit && !(d->phase == DISH_COOKING && c->linked < 0 && d->level < 0))) {
        const AiCookObject *food = ai_cooking_object_by_unit(w, d->food_unit);
        Json j = {0};
        jadd(&j, "slot", "%d", slot);
        jadd(&j, "pot", "%d", d->pot);
        jadd(&j, "food_unit", "%d", d->food_unit);
        jadd(&j, "cookware_linked", "%d", c ? c->linked : -1);
        jadd(&j, "food_present", "%d", food != NULL);
        ++a->recipes.failed;
        emit(seat, "RECOVER", &j, "dish %d left cookware %d without this companion (taken or returned elsewhere); dropped from the flow",
             d->food_unit, d->pot);
        release_slot(a, slot);
        return;
    }
    if (d->phase == DISH_CARRIED || d->phase == DISH_SERVING_REQUESTED) {
        set_dish_phase(seat, slot, DISH_READY_FOR_REMOVAL, "carrier returned the dish to the cookware");
        return;
    }
    if (d->phase == DISH_COOKING && removal_allowed(w, d) && !hold_for_seasoning(w, seat, d)) {
        char evidence[48];
        snprintf(evidence, sizeof(evidence), "cookware level %d", d->level);
        set_dish_phase(seat, slot, DISH_READY_FOR_REMOVAL, evidence);
    }
}

static void watch_pots(const AiCookWorld *w) {
    for (int pot = 0; pot < AI_COOK_POTS; ++pot) {
        if (pot_watch_unit[pot] < 0 || ai_cooking_pot_state(w, pot) != AI_COOK_POT_AVAILABLE) continue;
        const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, pot);
        const int seat = pot_watch_owner[pot];
        if (seat >= 0 && seat < AI_COOK_SEATS && agents[seat].profile) {
            Json j = {0};
            jadd(&j, "pot", "%d", pot);
            jadd(&j, "food_unit", "%d", pot_watch_unit[pot]);
            jadd(&j, "cookware_unit", "%d", c ? c->unit : -1);
            jstr(&j, "from", kDishNames[DISH_COOKWARE_CLEANUP_PENDING]);
            jstr(&j, "to", kDishNames[DISH_COOKWARE_AVAILABLE]);
            jstr(&j, "evidence", "cookware link cleared, level -1, state idle");
            emit(seat, "DISH_STATE", &j, "cookware %d available again after dish %d", pot, pot_watch_unit[pot]);
        }
        pot_watch_unit[pot] = -1;
    }
}

/* An empty plate rests at 0xa4, becomes 0 under a cursor and 1 once the cursor left; only a meal returns it to 0xa4. */
static int plate_state_free(int state) {
    return state == AI_COOK_IDLE || state == AI_COOK_PLATE_HOVERED || state == AI_COOK_PLATE_UNHOVERED;
}

static const char *plate_category(const AiCookObject *p) {
    if (!p) return "ABSENT";
    if (p->linked >= 0) return p->state == AI_COOK_PLATE_EATING || p->state == AI_COOK_PLATE_EAT_READY ? "FOOD_EATING" : "FOOD_FILLED";
    if (p->state == AI_COOK_PLATE_SERVED_DONE) return "CLEANUP_PENDING";
    return plate_state_free(p->state) ? "AVAILABLE" : "BUSY";
}

static void observe_meal(const AiCookWorld *w, int seat) {
    (void)w;
    const int cook = plate_cook[seat];
    int bonus[AI_COOK_BONUS_KINDS];
    ai_cook_dish_bonuses(food_of(plate_item[seat]), plate_variant[seat], plate_quality[seat], bonus);
    for (int k = 0; k < AI_COOK_BONUS_KINDS; ++k) observed_bonus[seat][k] += bonus[k];
    if (cook >= 0 && cook < AI_COOK_SEATS && agents[cook].profile) {
        for (int k = 0; k < AI_COOK_BONUS_KINDS; ++k) agents[cook].recipes.observed[k] += bonus[k];
        Json j = {0};
        jadd(&j, "item", "%d", plate_item[seat]);
        jstr(&j, "dish", ai_cook_dish_name(plate_item[seat], plate_variant[seat]));
        jadd(&j, "recipient_seat", "%d", seat);
        jadd(&j, "native_quality", "%.2f", (double)plate_quality[seat]);
        jadd(&j, "quality_observed", "%d", plate_observed[seat]);
        jbonus(&j, "bonus_percent", bonus, 1);
        jstr(&j, "source", ai_cook_bonus_source_name(plate_observed[seat] ? AI_COOK_BONUS_DERIVED : AI_COOK_BONUS_ESTIMATED));
        jstr(&j, "note", "the third bite was observed; the percentages apply the game's formula to the quality it stored");
        emit(cook, "BONUS_OBSERVED", &j, "%s eaten by seat %d: %d/%d/%d/%d%% (%s)", ai_cook_dish_name(plate_item[seat], plate_variant[seat]),
             seat, bonus[0], bonus[1], bonus[2], bonus[3], ai_cook_bonus_source_name(plate_observed[seat] ? AI_COOK_BONUS_DERIVED : AI_COOK_BONUS_ESTIMATED));
    }
    plate_cook[seat] = -1;
    plate_observed[seat] = 0;
}

static void watch_plates(const AiCookWorld *w) {
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, seat);
        const int linked = p ? p->linked : -1, bites = p ? p->bites : -1;
        const char *category = plate_category(p);
        if (strcmp(category, plate_state_name[seat]) && event_sink && seat_present(w, seat)) {
            char fields[160];
            snprintf(fields, sizeof(fields), "\"plate_seat\":%d,\"from\":\"%s\",\"to\":\"%s\",\"state\":%d,\"bites\":%d", seat,
                     plate_state_name[seat], category, p ? p->state : -1, bites);
            event_sink(-1, "PLATE_AVAILABILITY", fields);
        }
        snprintf(plate_state_name[seat], sizeof(plate_state_name[seat]), "%s", category);
        if (linked >= 0 && linked != plate_linked[seat]) ++plate_fills[seat];
        if (plate_bites[seat] > 0 && bites >= 0 && bites < plate_bites[seat]) ++plate_eaten[seat];
        if (agents[seat].profile && plate_bites[seat] > 0 && bites >= 0 && bites < plate_bites[seat]) {
            ++agents[seat].summary.eaten_bites;
            Json j = {0};
            jadd(&j, "plate_owner", "%d", seat);
            jadd(&j, "bites", "%d", bites);
            jadd(&j, "food_unit", "%d", plate_linked[seat]);
            jstr(&j, "attribution", "plate_owner");
            emit(seat, "EAT_OBSERVED", &j, "ate from own plate (%d bites left)", bites);
        }
        if (p && p->linked >= 0 && plate_cook[seat] >= 0) {
            const AiCookObject *f = ai_cooking_object_by_unit(w, p->linked);
            if (f && f->quality > 0.0f) plate_quality[seat] = f->quality, plate_observed[seat] = 1;
        }
        if (plate_bites[seat] > 0 && bites == 0 && plate_cook[seat] >= 0) observe_meal(w, seat);
        plate_linked[seat] = linked;
        plate_bites[seat] = bites;
    }
}

typedef struct {
    const AiCookObject *object;
    float score;
} Candidate;

typedef struct {
    Candidate best[8];
    int count;
    Json rejected;
    int rejections;
} Ranking;

static void rank_add(Ranking *r, const AiCookObject *o, float score) {
    int at = r->count < 8 ? r->count : 8;
    while (at > 0 && r->best[at - 1].score > score) --at;
    if (at >= 8) return;
    for (int i = (r->count < 8 ? r->count : 7); i > at; --i) r->best[i] = r->best[i - 1];
    r->best[at].object = o;
    r->best[at].score = score;
    if (r->count < 8) ++r->count;
}

static void rank_reject(Ranking *r, int unit, int item, const char *why) {
    ++r->rejections;
    if (r->rejections > 14) return;
    char key[24];
    snprintf(key, sizeof(key), "u%d", unit);
    char value[96];
    snprintf(value, sizeof(value), "%s%s%d", why, item > 0 ? " item " : "", item > 0 ? item : 0);
    jstr(&r->rejected, key, value);
}

static const AiCookObject *rank_pick(Agent *a, const Ranking *r, float tolerance) {
    int n = 0;
    while (n < r->count && r->best[n].score <= r->best[0].score + tolerance) ++n;
    return n ? r->best[random_between(a, 0, n - 1)].object : NULL;
}

/* A blocked step re-evaluates every frame; an empty ranking is logged at most every two seconds. */
static void log_candidates(int seat, const char *what, const Ranking *r, const AiCookObject *chosen) {
    Agent *a = &agents[seat];
    if (!chosen) {
        if (a->candidates_frame > 0 && a->now - a->candidates_frame < 120) return;
        a->candidates_frame = a->now;
    }
    Json j = {0};
    jstr(&j, "kind", what);
    char list[600];
    size_t n = 0;
    list[0] = 0;
    for (int i = 0; i < r->count && n < sizeof(list) - 48; ++i)
        n += (size_t)snprintf(list + n, sizeof(list) - n, "%s{\"unit\":%d,\"item\":%d,\"index\":%d,\"score\":%.1f}", i ? "," : "",
                              r->best[i].object->unit, r->best[i].object->item, r->best[i].object->index, r->best[i].score);
    jadd(&j, "ranking", "[%s]", list);
    jadd(&j, "rejected", "{%s}", r->rejected.text);
    jadd(&j, "rejected_count", "%d", r->rejections);
    jadd(&j, "selected_unit", "%d", chosen ? chosen->unit : -1);
    emit(seat, "CANDIDATES", &j, NULL);
}

static const AiCookObject *choose_seasoning(const AiCookWorld *w, int seat, const Dish *d, const char **blocker) {
    Agent *a = &agents[seat];
    Ranking r = {0};
    const AiCookSeat *s = &w->seats[seat];
    const AiCookFood *food = food_of(d->item);
    int listed = 0;
    for (int i = 0; i < w->object_count; ++i) {
        const AiCookObject *o = &w->objects[i];
        if (o->group != AI_COOK_FOOD || !ai_cooking_is_seasoning(o->item)) continue;
        ++listed;
        const int type = o->item - AI_COOK_FIRST_SEASONING;
        if (!ingredient_free(o)) {
            rank_reject(&r, o->unit, o->item, o->state == AI_COOK_FOOD_HELD ? "held" : "not idle");
            continue;
        }
        if (!o->positioned) {
            rank_reject(&r, o->unit, o->item, "unpositioned");
            continue;
        }
        if (d->season_mask >> type & 1u) {
            rank_reject(&r, o->unit, o->item, "already applied to this dish");
            continue;
        }
        if (unit_claimed_by_other(seat, o->unit) >= 0) {
            rank_reject(&r, o->unit, o->item, "reserved by another companion");
            continue;
        }
        if (human_hovers(w, o->unit)) {
            rank_reject(&r, o->unit, o->item, "the player's cursor is on it");
            continue;
        }
        if (avoided(a, o->unit)) {
            rank_reject(&r, o->unit, o->item, "failed recently");
            continue;
        }
        const float multiplier = food ? food->seasoning[type] : 1.0f;
        rank_add(&r, o, -multiplier * 300.0f + distance_to(s, o->touch_x, o->touch_y) * 0.2f + (float)random_between(a, 0, 20));
    }
    const AiCookObject *chosen = rank_pick(a, &r, 6.0f);
    log_candidates(seat, "seasoning", &r, chosen);
    if (!chosen && blocker)
        *blocker = !listed ? "no seasoning object listed" : r.rejections ? "no unused seasoning available (see CANDIDATES)" : "none";
    return chosen;
}

static int pots_free_for_others(const AiCookWorld *w, int self) {
    int n = 0;
    for (int pot = 0; pot < AI_COOK_POTS; ++pot)
        n += ai_cooking_pot_state(w, pot) == AI_COOK_POT_AVAILABLE && pot_claimed_by_other(self, pot) < 0;
    return n;
}

/* The player keeps a cookware free unless the player has been idle for a while or already cooks. */
static int human_needs_pot(const AiCookWorld *w) {
    for (int s = 0; s < AI_COOK_SEATS; ++s) {
        if (w->seats[s].kind != AI_COOK_SEAT_HUMAN) continue;
        int cooking = 0;
        for (int k = 0; k < AI_COOK_POTS; ++k) {
            const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, k);
            cooking |= c && c->linked >= 0 && c->placer == s;
        }
        if (!cooking && human_idle_frames[s] < HUMAN_IDLE_FRAMES) return 1;
    }
    return 0;
}

static int companions_needing_pot(int self) {
    int n = 0;
    for (int other = 0; other < AI_COOK_SEATS; ++other)
        if (other != self && agents[other].profile && !active_dishes(&agents[other]) && agents[other].reserved_pot[0] < 0) ++n;
    return n;
}

static int second_cookware_ok(const AiCookWorld *w, int seat) {
    const int free_pots = pots_free_for_others(w, seat), others = companions_needing_pot(seat), human = human_needs_pot(w);
    if (free_pots - others - human >= 1) return 1;
    Agent *a = &agents[seat];
    if (a->now - a->second_logged >= SECOND_LOG_FRAMES) {
        a->second_logged = a->now;
        Json j = {0};
        jadd(&j, "free_cookware", "%d", free_pots);
        jadd(&j, "companions_needing_cookware", "%d", others);
        jadd(&j, "player_reserve", "%d", human);
        emit(seat, "SECOND_COOKWARE_REJECTED", &j, "second dish: %d free cookware, %d companions and %d player reserve need one", free_pots,
             others, human);
    }
    return 0;
}

static int pot_human_busy(const AiCookWorld *w, int pot) {
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, pot);
    const AiCookObject *st = ai_cooking_object_of(w, AI_COOK_STATION, pot);
    return (c && human_hovers(w, c->unit)) || (st && human_hovers(w, st->unit));
}

static int choose_pot(const AiCookWorld *w, int seat, int second, const char **blocker) {
    Agent *a = &agents[seat];
    Ranking r = {0};
    const AiCookObject *anchor = ai_cooking_object_by_unit(w, a->planned_unit[second]);
    for (int pot = 0; pot < AI_COOK_POTS; ++pot) {
        const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, pot);
        const AiCookObject *st = ai_cooking_object_of(w, AI_COOK_STATION, pot);
        if (!c || c->unit < 0) continue;
        const AiCookPotState ps = ai_cooking_pot_state(w, pot);
        if (ps != AI_COOK_POT_AVAILABLE) {
            rank_reject(&r, c->unit, pot, ai_cooking_pot_state_name(ps));
            continue;
        }
        if (pot_claimed_by_other(seat, pot) >= 0) {
            rank_reject(&r, c->unit, pot, "reserved by another companion");
            continue;
        }
        if (pot_human_busy(w, pot)) {
            rank_reject(&r, c->unit, pot, "the player's cursor is on it");
            continue;
        }
        if (avoided(a, c->unit)) {
            rank_reject(&r, c->unit, pot, "failed recently");
            continue;
        }
        float score = (float)random_between(a, 0, 40);
        if (pot == a->preferred_pot) score -= 400.0f;
        else if (a->profile->sticky_cookware && pot == a->last_pot) score -= 250.0f;
        for (int other = 0; other < AI_COOK_SEATS; ++other)
            if (other != seat && agents[other].profile && agents[other].preferred_pot == pot) score += 300.0f;
        const float ax = anchor ? anchor->touch_x : w->seats[seat].x, ay = anchor ? anchor->touch_y : w->seats[seat].y;
        if (st && st->positioned) score += hypotf(st->touch_x - ax, st->touch_y - ay) * 0.3f;
        rank_add(&r, c, score);
    }
    const AiCookObject *chosen = rank_pick(a, &r, 20.0f);
    log_candidates(seat, "cookware", &r, chosen);
    if (!chosen) {
        if (blocker) *blocker = "no available cookware (all in use, cleaning up, reserved or used by the player)";
        return -1;
    }
    return chosen->index;
}

static int plate_eligible(const AiCookWorld *w, int self, int seat, const char **why) {
    const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, seat);
    if (!seat_present(w, seat)) return *why = "seat empty or remote", 0;
    if (!p || p->unit < 0) return *why = "no plate object", 0;
    if (p->linked >= 0)
        return *why = p->state == AI_COOK_PLATE_EATING || p->state == AI_COOK_PLATE_EAT_READY ? "plate occupied: the meal is being eaten"
                                                                                               : "plate occupied: food on it",
               0;
    if (p->state == AI_COOK_PLATE_SERVED_DONE) return *why = "plate cleanup pending after the last bite", 0;
    if (!plate_state_free(p->state)) return *why = "plate in an unknown state", 0;
    if (plate_claimed_by_other(self, seat) >= 0) return *why = "reserved: another companion is serving it", 0;
    for (int h = 0; h < AI_COOK_SEATS; ++h)
        if (w->seats[h].kind == AI_COOK_SEAT_HUMAN && w->seats[h].hover_unit == p->unit &&
            ai_cooking_seat_carry(w, h, NULL) == AI_COOK_CARRY_DISH)
            return *why = "the player is serving it", 0;
    return 1;
}

static int pending_claims(int self, int plate) {
    int n = 0;
    for (int other = 0; other < AI_COOK_SEATS; ++other) n += other != self && agents[other].profile && agents[other].planned_recipient == plate;
    return n;
}

/* Bites a meal served now can still deliver: the first comes about EAT_FIRST_BITE_FRAMES after the plate is filled, the
 * others every 64 frames. */
static int bites_possible(const AiCookWorld *w) {
    const int left = w->frames_left - SERVE_FRAMES - EAT_FIRST_BITE_FRAMES;
    if (left < 0) return 0;
    const int bites = 1 + left / 64;
    return bites > 3 ? 3 : bites;
}

static int estimated_total(int seat) {
    int total = 0;
    for (int k = 0; k < AI_COOK_BONUS_KINDS; ++k) total += estimated_bonus[seat][k];
    return total;
}

static int choose_recipient_ranked(const AiCookWorld *w, int seat, int quiet) {
    Agent *a = &agents[seat];
    const AiCookProfile *p = a->profile;
    Ranking r = {0};
    char people[700];
    size_t pn = 0;
    people[0] = 0;
    const int bites = bites_possible(w);
    for (int s = 0; s < AI_COOK_SEATS; ++s) {
        const char *why = NULL;
        const AiCookObject *plate = ai_cooking_object_of(w, AI_COOK_PLATE, s);
        if (backed_off(a, ACT_SERVE_DISH, 100 + s)) why = "serving paused after repeated failures";
        else if (plate && avoided(a, plate->unit)) why = "the cursor could not reach it recently";
        if (why || !plate_eligible(w, seat, s, &why)) {
            rank_reject(&r, plate ? plate->unit : -1, s, why);
            if (pn < sizeof(people) - 200)
                pn += (size_t)snprintf(people + pn, sizeof(people) - pn,
                                       "%s{\"seat\":%d,\"kind\":\"%s\",\"eligible\":0,\"reason\":\"%s\",\"meals\":%d,\"pending\":%d}", pn ? "," : "", s,
                                       w->seats[s].kind == AI_COOK_SEAT_HUMAN ? "human" : w->seats[s].kind == AI_COOK_SEAT_AI ? "CPU" : "none", why,
                                       plate_fills[s], pending_claims(seat, s));
            continue;
        }
        const int is_human = w->seats[s].kind == AI_COOK_SEAT_HUMAN;
        float score = (float)plate_fills[s] * FAIR_WEIGHT + (float)pending_claims(seat, s) * PENDING_WEIGHT +
                      (plate_fills[s] == 0 ? NEVER_FED_BONUS : 0.0f) + (float)random_between(a, 0, 30) + (float)estimated_total(s) * 2.0f +
                      (bites == 0 ? 400.0f : (float)(3 - bites) * 60.0f);
        float px = 0, py = 0;
        const int known = ai_cooking_learned_point(plate->unit, AI_COOK_CARRY_DISH, &px, &py);
        switch (p->serve) {
        case AI_COOK_SERVE_COMPANION: score += is_human ? 1000.0f : 0.0f; break;
        case AI_COOK_SERVE_HUMAN_FIRST:
            score += is_human ? -1000.0f : 0.0f;
            if (is_human && a->repeat_recipient >= 2 && a->last_recipient == s) score += 1500.0f;
            break;
        case AI_COOK_SERVE_LEAST_FED: score += (s == a->last_recipient ? 150.0f : 0.0f) + (s == seat ? 80.0f : 0.0f); break;
        case AI_COOK_SERVE_NEAREST: score += (known ? distance_to(&w->seats[seat], px, py) : NEAREST_UNKNOWN) * 0.5f; break;
        }
        rank_add(&r, plate, score);
        if (pn < sizeof(people) - 200)
            pn += (size_t)snprintf(people + pn, sizeof(people) - pn,
                                   "%s{\"seat\":%d,\"kind\":\"%s\",\"eligible\":1,\"score\":%.0f,\"meals\":%d,\"pending\":%d,\"estimated_bonus_total\":%d,"
                                   "\"bites_possible\":%d}",
                                   pn ? "," : "", s, is_human ? "human" : "CPU", (double)score, plate_fills[s], pending_claims(seat, s),
                                   estimated_total(s), bites);
    }
    const AiCookObject *chosen = rank_pick(a, &r, p->serve == AI_COOK_SERVE_NEAREST ? 80.0f : 40.0f);
    if (!quiet) {
        log_candidates(seat, "recipient", &r, chosen);
        if (chosen || a->now - a->recipient_logged >= 120) {
            if (!chosen) a->recipient_logged = a->now;
            Json j = {0};
            jadd(&j, "participants", "[%s]", people);
            jadd(&j, "selected_seat", "%d", chosen ? chosen->index : -1);
            jadd(&j, "frames_left", "%d", w->frames_left);
            emit(seat, "RECIPIENT_RANKING", &j, NULL);
        }
    }
    return chosen ? chosen->index : -1;
}

static int choose_recipient(const AiCookWorld *w, int seat) {
    return choose_recipient_ranked(w, seat, 0);
}

/* Stands in for an item the game's food table does not list, so the companions keep cooking. */
static const AiCookFood kNeutralFood = {{300, 300, 300}, 900, 1000, 0, {{1000, 200, 200, 200}, {1000, 200, 200, 200}}, {1, 1, 1, 1, 1}};

typedef struct {
    int unit, item, pot, variant, special;
    AiCookRecipeResult r;
} PlanCandidate;

static unsigned seasonings_on_table(const AiCookWorld *w) {
    unsigned mask = 0;
    for (int i = 0; i < w->object_count; ++i) {
        const AiCookObject *o = &w->objects[i];
        if (o->group == AI_COOK_FOOD && ai_cooking_is_seasoning(o->item)) mask |= 1u << (o->item - AI_COOK_FIRST_SEASONING);
    }
    return mask;
}

static int want_seasonings(Agent *a, unsigned present) {
    const AiCookWeights *weights = ai_cook_weights(a->profile_id);
    int types = 0;
    for (int k = 0; k < AI_COOK_SEASONING_TYPES; ++k) types += present >> k & 1u;
    const int limit = weights && weights->seasonings < types ? weights->seasonings : types;
    if (limit <= 0 || !chance(a, a->profile->season_percent)) return 0;
    int n = 1;
    while (n < limit && chance(a, a->profile->second_season_percent)) ++n;
    return n;
}

static AiCookAvailability item_availability(const AiCookWorld *w, int seat, int item) {
    int found = 0, idle = 0, claimed = 0, human = 0, companion = 0, spawning = 0;
    for (int i = 0; i < w->object_count; ++i) {
        const AiCookObject *o = &w->objects[i];
        if (o->group != AI_COOK_FOOD || o->item != item) continue;
        found = 1;
        if (o->state == AI_COOK_FOOD_HELD) {
            for (int s = 0; s < AI_COOK_SEATS; ++s) {
                if (w->seats[s].held != o->address) continue;
                human |= w->seats[s].kind == AI_COOK_SEAT_HUMAN;
                companion |= w->seats[s].kind == AI_COOK_SEAT_AI;
            }
        } else if (o->state == AI_COOK_FOOD_SPAWNING || o->state == AI_COOK_FOOD_APPEARING) {
            spawning = 1;
        } else if (ingredient_free(o) && o->positioned) {
            if (unit_claimed_by_other(seat, o->unit) >= 0) claimed = 1;
            else if (!human_hovers(w, o->unit) && !avoided(&agents[seat], o->unit)) idle = 1;
        }
    }
    if (!found) return ai_cook_absent_reason(item, w->camp);
    if (idle) return AI_COOK_AVAILABLE;
    if (claimed) return AI_COOK_RESERVED;
    if (human) return AI_COOK_HELD_BY_HUMAN;
    if (companion) return AI_COOK_HELD_BY_COMPANION;
    return spawning ? AI_COOK_RESPAWNING : AI_COOK_TEMPORARILY_UNAVAILABLE;
}

static const char *pot_unusable(const AiCookWorld *w, int seat, int pot, int slot) {
    const Agent *a = &agents[seat];
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, pot);
    if (!c || c->unit < 0) return "cookware not found";
    if (ai_cooking_pot_state(w, pot) != AI_COOK_POT_AVAILABLE) return ai_cooking_pot_state_name(ai_cooking_pot_state(w, pot));
    if (pot_claimed_by_other(seat, pot) >= 0) return "reserved by another companion";
    if (pot_human_busy(w, pot)) return "the player's cursor is on it";
    if (avoided(a, c->unit)) return "failed recently";
    for (int other = 0; other < SLOTS; ++other)
        if (other != slot && (a->reserved_pot[other] == pot || (dish_active(&a->dish[other]) && a->dish[other].pot == pot)))
            return "used by this companion's other dish";
    return NULL;
}

static const char *ingredient_unusable(const AiCookWorld *w, int seat, const AiCookObject *o) {
    if (!ingredient_free(o)) return o->state == AI_COOK_FOOD_HELD ? "held" : "not idle";
    if (!o->positioned) return "unpositioned";
    if (unit_claimed_by_other(seat, o->unit) >= 0) return "reserved by another companion";
    if (human_hovers(w, o->unit)) return "the player's cursor is on it";
    if (avoided(&agents[seat], o->unit)) return "failed recently";
    return NULL;
}

static int plan_still_valid(const AiCookWorld *w, int seat, int slot, int holding) {
    const RecipePlan *p = &agents[seat].plan[slot];
    if (!p->valid) return 0;
    if (!holding) {
        const AiCookObject *o = ai_cooking_object_by_unit(w, p->unit);
        if (!o || ingredient_unusable(w, seat, o)) return 0;
    }
    return !pot_unusable(w, seat, p->pot, slot);
}

static void log_recipe_ranking(const AiCookWorld *w, int seat, const PlanCandidate *list, int count, const int *order,
                               int feasible, int rejected, const Json *rejections, int chosen) {
    Agent *a = &agents[seat];
    if (chosen < 0) {
        if (a->ranked_frame > 0 && a->now - a->ranked_frame < 120) return;
        a->ranked_frame = a->now;
    }
    Json j = {0};
    char text[1500];
    size_t n = 0;
    text[0] = 0;
    for (int i = 0; i < feasible && i < PLAN_LISTED && n < sizeof(text) - 260; ++i) {
        const PlanCandidate *c = &list[order[i]];
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "%s{\"item\":%d,\"name\":\"%s\",\"pot\":%d,\"cookware\":\"%s\",\"dish\":\"%s\",\"special\":%d,"
                              "\"score\":%.1f,\"quality\":%.2f,\"bonus\":[%d,%d,%d,%d],\"seasonings\":%d,\"availability\":\"AVAILABLE\"}",
                              i ? "," : "", c->item, ai_cook_ingredient(c->item) ? ai_cook_ingredient(c->item)->name : "?", c->pot,
                              ai_cook_cookware_name(c->pot), ai_cook_dish_name(c->item, c->variant), c->special, (double)c->r.score,
                              (double)c->r.quality, c->r.bonus[0], c->r.bonus[1], c->r.bonus[2], c->r.bonus[3], c->r.seasonings);
    }
    jadd(&j, "candidates", "[%s]", text);
    jadd(&j, "feasible", "%d", feasible);
    jadd(&j, "rejected", "%d", rejected);
    jadd(&j, "selected_item", "%d", chosen >= 0 ? list[chosen].item : -1);
    jadd(&j, "frames_left", "%d", w->frames_left);
    emit(seat, "RECIPE_EVALUATED", &j, NULL);
    if (rejected) {
        Json r = {0};
        jadd(&r, "rejections", "{%s}", rejections->text);
        jadd(&r, "count", "%d", rejected);
        emit(seat, "RECIPE_REJECTED", &r, NULL);
    }
    (void)count;
}

static void release_gourmet(int seat, const char *how, int item, int unit);

/* Scores every available (ingredient, cookware) pair with the profile's weights and picks among the comparably good
 * ones. `fixed_pot` keeps an existing cookware reservation; `holding` plans the cookware of the ingredient in hand. */
static int plan_recipe(const AiCookWorld *w, int seat, int slot, int fixed_pot, const char **blocker) {
    Agent *a = &agents[seat];
    const AiCookProfile *p = a->profile;
    const AiCookWeights *weights = ai_cook_weights(a->profile_id);
    int held_unit = -1;
    const int holding = ai_cooking_seat_carry(w, seat, &held_unit) == AI_COOK_CARRY_FOOD;
    const AiCookObject *held = holding ? ai_cooking_object_by_unit(w, held_unit) : NULL;
    int recipient = a->planned_recipient;
    if (recipient < 0) recipient = choose_recipient_ranked(w, seat, 1);
    const unsigned present = seasonings_on_table(w);
    const AiCookSeat *cursor = &w->seats[seat];
    static PlanCandidate list[PLAN_CANDIDATES];
    int count = 0, rejected = 0, any_time_reject = 0;
    Json rejections = {0};
    for (int i = 0; i < w->object_count && count < PLAN_CANDIDATES; ++i) {
        const AiCookObject *o = &w->objects[i];
        if (o->group != AI_COOK_FOOD || ai_cooking_is_seasoning(o->item)) continue;
        if (holding && (!held || o->unit != held->unit)) continue;
        const char *why = holding ? NULL : ingredient_unusable(w, seat, o);
        if (why) {
            ++rejected;
            if (rejected <= 10) {
                char key[24];
                snprintf(key, sizeof(key), "u%d", o->unit);
                char value[96];
                snprintf(value, sizeof(value), "%s item %d", why, o->item);
                jstr(&rejections, key, value);
            }
            continue;
        }
        const AiCookFood *food = food_of(o->item) ? food_of(o->item) : &kNeutralFood;
        for (int pot = 0; pot < AI_COOK_POTS && count < PLAN_CANDIDATES; ++pot) {
            if (fixed_pot >= 0 && pot != fixed_pot) continue;
            if (pot_unusable(w, seat, pot, slot)) continue;
            const AiCookObject *st = ai_cooking_object_of(w, AI_COOK_STATION, pot);
            PlanCandidate *c = &list[count];
            c->unit = o->unit;
            c->item = o->item;
            c->pot = pot;
            c->variant = ai_cook_cookware_variant(pot);
            c->special = ai_cook_special_ingredient(o->item, w->camp);
            AiCookRecipeInput in = {0};
            in.item = o->item;
            in.pot = pot;
            in.variant = c->variant;
            in.special = c->special;
            in.frames_left = w->frames_left;
            in.prep_frames = new_dish_frames(a, o->item);
            in.safe_frames = new_dish_safe_frames(a, o->item);
            in.margin_frames = p->finish_margin;
            in.seasonings_present = w->frames_left >= p->season_min_frames ? present : 0;
            in.seasonings_wanted = weights ? weights->seasonings : 0;
            in.recipient = recipient;
            for (int k = 0; k < AI_COOK_BONUS_KINDS && recipient >= 0 && recipient < AI_COOK_SEATS; ++k)
                in.estimated[k] = estimated_bonus[recipient][k];
            in.repeats = (o->item >= 0 && o->item < (int)(sizeof(camp_item_count) / sizeof(camp_item_count[0])) ? camp_item_count[o->item] : 0) +
                         (a->last_item == o->item ? 1 : 0);
            float travel = holding ? 0.0f : distance_to(cursor, o->touch_x, o->touch_y);
            if (st && st->positioned) travel += hypotf(st->touch_x - o->touch_x, st->touch_y - o->touch_y);
            travel -= pot == a->preferred_pot ? 150.0f : (p->sticky_cookware && pot == a->last_pot ? 80.0f : 0.0f);
            in.travel = travel > 0.0f ? travel : 0.0f;
            for (int other = 0; other < AI_COOK_SEATS; ++other)
                for (int sl = 0; sl < SLOTS && other != seat; ++sl)
                    in.contention += agents[other].profile && agents[other].planned_unit[sl] >= 0 && agents[other].planned_item[sl] == o->item;
            ai_cook_evaluate_recipe(weights, food, &in, &c->r);
            if (c->r.reject) {
                any_time_reject |= !strcmp(c->r.reject, "cannot finish before the timer");
                ++rejected;
                if (rejected <= 10) {
                    char key[24];
                    snprintf(key, sizeof(key), "u%d/p%d", o->unit, pot);
                    char value[96];
                    snprintf(value, sizeof(value), "%s item %d", c->r.reject, o->item);
                    jstr(&rejections, key, value);
                }
                continue;
            }
            ++count;
        }
    }
    int order[PLAN_CANDIDATES], feasible = 0;
    for (int i = 0; i < count; ++i) {
        int at = feasible;
        while (at > 0 && list[order[at - 1]].r.score < list[i].r.score) {
            order[at] = order[at - 1];
            --at;
        }
        order[at] = i;
        ++feasible;
    }
    if (!feasible) {
        if (seat == gourmet_seat) release_gourmet(seat, "no feasible recipe", -1, -1);
        log_recipe_ranking(w, seat, list, count, order, 0, rejected, &rejections, -1);
        if (blocker) *blocker = any_time_reject ? "no recipe can finish before the timer" : "no available ingredient and cookware pair";
        return 0;
    }
    const float best = list[order[0]].r.score;
    float tolerance = (best > 0.0f ? best : -best) * (weights ? weights->spread : 0.1f);
    if (tolerance < 1.0f) tolerance = 1.0f;
    int near = 0;
    while (near < feasible && list[order[near]].r.score >= best - tolerance) ++near;
    const int rank = near > 1 ? random_between(a, 0, near - 1) : 0;
    const PlanCandidate *c = &list[order[rank]];
    int chosen = order[rank];
    log_recipe_ranking(w, seat, list, count, order, feasible, rejected, &rejections, chosen);

    /* The best recipe of the camp's ingredient list that is not available now, for the fallback record. */
    const AiCookIngredient *wish = NULL;
    float wish_score = c->r.score;
    AiCookAvailability wish_state = AI_COOK_AVAILABILITY_UNKNOWN;
    for (int item = AI_COOK_FIRST_INGREDIENT; item < AI_COOK_FIRST_INGREDIENT + AI_COOK_INGREDIENT_COUNT && w->camp >= 0; ++item) {
        const AiCookIngredient *ing = ai_cook_ingredient(item);
        if (!ing || !(ing->camps >> w->camp & 1u) || !food_of(item) || !ai_cook_special_ingredient(item, w->camp)) continue;
        const AiCookAvailability state = item_availability(w, seat, item);
        if (state == AI_COOK_AVAILABLE) continue;
        for (int variant = 0; variant < 2; ++variant) {
            AiCookRecipeInput in = {0};
            AiCookRecipeResult r;
            in.item = item;
            in.variant = variant;
            in.special = ai_cook_special_ingredient(item, w->camp);
            in.frames_left = 1 << 20;
            in.prep_frames = new_dish_frames(a, item);
            in.seasonings_present = present;
            in.seasonings_wanted = weights ? weights->seasonings : 0;
            in.recipient = recipient;
            ai_cook_evaluate_recipe(weights, food_of(item), &in, &r);
            if (!r.reject && r.score > wish_score + 1.0f) {
                wish_score = r.score;
                wish = ing;
                wish_state = state;
            }
        }
        if (!missing_logged[item - AI_COOK_FIRST_INGREDIENT]) {
            missing_logged[item - AI_COOK_FIRST_INGREDIENT] = 1;
            ++a->recipes.missing_special[item - AI_COOK_FIRST_INGREDIENT];
            Json m = {0};
            jadd(&m, "item", "%d", item);
            jstr(&m, "name", ing->name);
            jstr(&m, "availability", ai_cook_availability_name(state));
            const AiCookBossGate *gate = ai_cook_boss_gate(item);
            jadd(&m, "boss_round", "%d", gate ? gate->round : -1);
            jadd(&m, "boss_route", "%d", gate ? gate->route : -1);
            emit(seat, "RARE_INGREDIENT_UNAVAILABLE", &m, "%s unavailable (%s)", ing->name, ai_cook_availability_name(state));
        }
    }

    RecipePlan *plan = &a->plan[slot];
    const int replan = plan->made;
    const int previous_unit = plan->unit, previous_item = plan->item, previous_pot = plan->pot;
    char previous_dish[48] = "";
    const char *cause = "replanned from the native state";
    if (replan) {
        snprintf(previous_dish, sizeof(previous_dish), "%s", ai_cook_dish_name(previous_item, plan->variant));
        const AiCookObject *previous = ai_cooking_object_by_unit(w, previous_unit);
        const char *blocked_by = previous && !holding ? ingredient_unusable(w, seat, previous) : NULL;
        if (holding) cause = "the reserved cookware became unusable while the ingredient was held";
        else if (!previous) cause = "the planned ingredient is gone";
        else if (blocked_by) cause = blocked_by;
        else if (pot_unusable(w, seat, previous_pot, slot)) cause = pot_unusable(w, seat, previous_pot, slot);
    }
    plan->valid = plan->made = 1;
    plan->unit = c->unit;
    plan->item = c->item;
    plan->pot = c->pot;
    plan->variant = c->variant;
    plan->recipient = recipient;
    plan->score = c->r.score;
    const int top_item = c->item == list[order[0]].item;
    plan->rank = top_item ? 0 : (rank > 0 ? rank : 1);
    a->planned_unit[slot] = c->unit;
    a->planned_item[slot] = c->item;
    a->reserved_pot[slot] = c->pot;
    a->first_planned = 1;
    if (seat == gourmet_seat) release_gourmet(seat, "first recipe reserved", c->item, c->unit);
    if (a->last_fault_unit >= 0) {
        Json rs = {0};
        jadd(&rs, "previous_unit", "%d", a->last_fault_unit);
        jadd(&rs, "selected_unit", "%d", c->unit);
        jadd(&rs, "same_unit", "%d", a->last_fault_unit == c->unit);
        jstr(&rs, "reason", a->last_fault_unit == c->unit ? "the unavailability ended" : "the previous target is inaccessible");
        emit(seat, "TARGET_RESELECTED", &rs, "target %d replaced by %d after a targeting failure", a->last_fault_unit, c->unit);
        a->last_fault_unit = -1;
    }

    {
        const AiCookObject *cw = ai_cooking_object_of(w, AI_COOK_COOKWARE, c->pot);
        Json rj = {0};
        jadd(&rj, "slot", "%d", slot);
        jadd(&rj, "pot", "%d", c->pot);
        jadd(&rj, "cookware_unit", "%d", cw ? cw->unit : -1);
        jstr(&rj, "result", "RESERVED");
        jadd(&rj, "preferred", "%d", c->pot == a->preferred_pot);
        emit(seat, "RESERVATION", &rj, "cookware %d (unit %d) reserved for dish slot %d", c->pot, cw ? cw->unit : -1, slot);
    }
    const AiCookFood *food = food_of(c->item);
    const AiCookIngredient *ing = ai_cook_ingredient(c->item);
    if (replan) {
        ++a->recipes.replanned;
        if (a->recipes.history_count) snprintf(a->recipes.history[(a->recipes.history_count - 1) % 6], sizeof(a->recipes.history[0]), "%s", ai_cook_dish_name(c->item, c->variant));
    } else {
        ++a->recipes.selected;
        ++a->recipes.top_available;
        snprintf(a->recipes.history[a->recipes.history_count % 6], sizeof(a->recipes.history[0]), "%s", ai_cook_dish_name(c->item, c->variant));
        ++a->recipes.history_count;
    }
    char reason[160];
    if (wish)
        snprintf(reason, sizeof(reason), "best feasible alternative: %s unavailable (%s)", wish->name, ai_cook_availability_name(wish_state));
    else if (rank == 0)
        snprintf(reason, sizeof(reason), "highest scored feasible recipe");
    else if (top_item)
        snprintf(reason, sizeof(reason), "best ingredient; cookware chosen among equally useful options");
    else
        snprintf(reason, sizeof(reason), "comparable to the best (within %.0f%%), chosen for variety", (double)(weights ? weights->spread * 100.0f : 10.0f));
    Json j = {0};
    jadd(&j, "slot", "%d", slot);
    jadd(&j, "ingredient_unit", "%d", c->unit);
    jadd(&j, "ingredient_item", "%d", c->item);
    jstr(&j, "ingredient", ing ? ing->name : "?");
    jstr(&j, "availability", "AVAILABLE");
    jadd(&j, "special", "%d", c->special);
    jadd(&j, "pot", "%d", c->pot);
    jstr(&j, "cookware", ai_cook_cookware_name(c->pot));
    jstr(&j, "dish", ai_cook_dish_name(c->item, c->variant));
    if (food) jbonus(&j, "base_bonus_percent", food->bonus[c->variant], 100);
    jbonus(&j, "expected_bonus_percent", c->r.bonus, 1);
    jadd(&j, "expected_quality", "%.2f", (double)c->r.quality);
    jadd(&j, "intended_recipient", "%d", recipient);
    if (recipient >= 0 && recipient < AI_COOK_SEATS) {
        jbonus(&j, "recipient_estimated_percent", estimated_bonus[recipient], 1);
        jstr(&j, "recipient_bonus_source", ai_cook_bonus_source_name(AI_COOK_BONUS_ESTIMATED));
    }
    jadd(&j, "prep_seconds", "%.1f", (double)new_dish_frames(a, c->item) / FPS);
    jadd(&j, "estimate_best_frames", "%d", new_dish_frames_mode(a, c->item, EST_BEST));
    jadd(&j, "estimate_expected_frames", "%d", new_dish_frames(a, c->item));
    jadd(&j, "estimate_conservative_frames", "%d", new_dish_frames_mode(a, c->item, EST_CONSERVATIVE));
    jadd(&j, "seasoning_plan", "%d", c->r.seasonings);
    jadd(&j, "frames_left", "%d", w->frames_left);
    jadd(&j, "score", "%.1f", (double)c->r.score);
    jadd(&j, "best_score", "%.1f", (double)best);
    jadd(&j, "rank", "%d", plan->rank);
    jstr(&j, "reason", reason);
    if (replan) {
        jstr(&j, "previous_dish", previous_dish);
        jadd(&j, "previous_item", "%d", previous_item);
        jadd(&j, "previous_unit", "%d", previous_unit);
        jadd(&j, "previous_pot", "%d", previous_pot);
        jstr(&j, "cause", cause);
        emit(seat, "RECIPE_REPLANNED", &j, "%s replanned as %s (cookware %d -> %d): %s", previous_dish,
             ai_cook_dish_name(c->item, c->variant), previous_pot, c->pot, cause);
    } else {
        emit(seat, "RECIPE_SELECTED", &j, "Selected %s | cookware: %s | base %d/%d/%d/%d%% | recipient seat %d | %s | %d s left",
             ai_cook_dish_name(c->item, c->variant), ai_cook_cookware_name(c->pot),
             food ? food->bonus[c->variant][0] / 100 : 0, food ? food->bonus[c->variant][1] / 100 : 0,
             food ? food->bonus[c->variant][2] / 100 : 0, food ? food->bonus[c->variant][3] / 100 : 0, recipient, reason,
             w->frames_left / FPS);
    }
    Json t = {0};
    jadd(&t, "pot", "%d", c->pot);
    jstr(&t, "cookware", ai_cook_cookware_name(c->pot));
    jstr(&t, "dish", ai_cook_dish_name(c->item, c->variant));
    jadd(&t, "alternative_dish", "\"%s\"", ai_cook_dish_name(c->item, !c->variant));
    jstr(&t, "reason", "same item, cookware scored per recipient and weights");
    emit(seat, "COOKWARE_TYPE_SELECTED", &t, NULL);
    if (wish && !replan) {
        ++a->recipes.fallbacks;
        Json f = {0};
        jstr(&f, "preferred", wish->name);
        jstr(&f, "preferred_state", ai_cook_availability_name(wish_state));
        jstr(&f, "selected", ai_cook_dish_name(c->item, c->variant));
        emit(seat, "RECIPE_FALLBACK", &f, "%s unavailable (%s); selected %s as the best feasible alternative", wish->name,
             ai_cook_availability_name(wish_state), ai_cook_dish_name(c->item, c->variant));
    }
    return 1;
}

static void add_search(Action *x, float px, float py) {
    if (x->search_count < SEARCH_POINTS) {
        x->search_x[x->search_count] = px;
        x->search_y[x->search_count] = py;
        ++x->search_count;
    }
}

static void build_ring_search(Agent *a, Action *x, float cx, float cy) {
    x->search_count = x->search_index = 0;
    static const float radii[] = {30.0f, 60.0f, 95.0f, 130.0f, 170.0f, 210.0f};
    const float start = (float)random_between(a, 0, 359) * 0.0174533f;
    for (int r = 0; r < 6; ++r)
        for (int k = 0; k < 8; ++k) {
            const float angle = start + (float)k * 0.785398f + (float)r * 0.39f;
            add_search(x, cx + cosf(angle) * radii[r], cy + sinf(angle) * radii[r]);
        }
}

/* A plate never seen yet: sweep the row where another plate was verified, or the lower half of the table. */
static void build_row_search(const AiCookWorld *w, int dir, Action *x) {
    x->search_count = x->search_index = 0;
    float row = 0.0f;
    int rows = 0;
    for (int s = 0; s < AI_COOK_SEATS; ++s) {
        const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, s);
        float px, py;
        if (p && (ai_cooking_learned_point(p->unit, AI_COOK_CARRY_DISH, &px, &py) ||
                  ai_cooking_learned_point(p->unit, AI_COOK_CARRY_NONE, &px, &py)))
            row += py, ++rows;
    }
    const float ys[3] = {rows ? row / (float)rows : 240.0f, rows ? row / (float)rows - 60.0f : 160.0f,
                         rows ? row / (float)rows + 50.0f : 300.0f};
    for (int band = 0; band < 3; ++band)
        for (int k = 0; k <= 13; ++k) {
            const int i = (band & 1) ? 13 - k : k;
            add_search(x, (float)dir * (-520.0f + 80.0f * (float)i), ys[band]);
        }
}

/* A point inside the station's stir or remove control, varied within its middle; the hover word alone only names the
 * station, and the handler ignores clicks outside the control. */
static int aim_control(const AiCookWorld *w, Agent *a, Action *x, int exact) {
    const int control = control_of(x->kind);
    const AiCookObject *station = control >= 0 ? ai_cooking_object_of(w, AI_COOK_STATION, x->pot) : NULL;
    if (!station || !station->controls_valid) return 0;
    const float *r = station->control[control];
    const float cx = (r[0] + r[2]) * 0.5f, cy = (r[1] + r[3]) * 0.5f;
    const float jx = exact ? 0.0f : (r[2] - r[0]) * 0.2f, jy = exact ? 0.0f : (r[3] - r[1]) * 0.2f;
    x->aim_x = cx + jx * (float)random_between(a, -100, 100) / 100.0f;
    x->aim_y = cy + jy * (float)random_between(a, -100, 100) / 100.0f;
    x->aim_source = control == AI_COOK_CONTROL_STIR ? "station stir control" : "station remove control";
    return 1;
}

static void aim_for(const AiCookWorld *w, Agent *a, Action *x) {
    const AiCookObject *t = ai_cooking_object_by_unit(w, x->hover_unit);
    float px, py;
    x->search_count = x->search_index = 0;
    if (aim_control(w, a, x, a->same_kind == (int)x->kind && a->same_pot == x->pot && a->same_count >= SAME_FAILURE_ESCALATE))
        return;
    int cross = 0;
    const int food_target = t && t->group == AI_COOK_FOOD && t->positioned;
    int known = best_point(x->hover_unit, x->context, &px, &py, &cross);
    while (known && food_target && !food_point_plausible(t, px, py)) {
        distrust_point(x->hover_unit, px, py);
        known = best_point(x->hover_unit, x->context, &px, &py, &cross);
    }
    if (known) {
        x->aim_x = px + (float)random_between(a, -AIM_JITTER, AIM_JITTER);
        x->aim_y = py + (float)random_between(a, -AIM_JITTER, AIM_JITTER);
        x->aim_source = cross ? "verified native hover point (other carry state)" : "verified native hover point";
        x->cache = cross ? CACHE_CROSS : CACHE_HIT;
        return;
    }
    x->cache = CACHE_MISS;
    if (t && t->positioned) {
        x->aim_x = t->touch_x;
        x->aim_y = t->touch_y;
        x->aim_source = "native touch point";
        return;
    }
    const AiCookObject *held_food = t && t->linked >= 0 ? ai_cooking_object_by_unit(w, t->linked) : NULL;
    if (held_food && held_food->positioned && (t->group == AI_COOK_COOKWARE || t->group == AI_COOK_PLATE)) {
        x->aim_x = held_food->touch_x;
        x->aim_y = held_food->touch_y;
        x->aim_source = t->group == AI_COOK_COOKWARE ? "food inside the cookware" : "food on the plate";
        build_ring_search(a, x, x->aim_x, x->aim_y);
        return;
    }
    if (t && t->group == AI_COOK_COOKWARE) {
        const AiCookObject *st = ai_cooking_object_of(w, AI_COOK_STATION, t->index);
        if (st && st->positioned) {
            x->aim_x = st->touch_x;
            x->aim_y = st->touch_y;
            x->aim_source = "station of the same pot";
            build_ring_search(a, x, x->aim_x, x->aim_y);
            return;
        }
    }
    build_row_search(w, chance(a, 50) ? 1 : -1, x);
    x->aim_x = x->search_count ? x->search_x[0] : w->seats[0].x;
    x->aim_y = x->search_count ? x->search_y[0] : w->seats[0].y;
    x->aim_source = "search sweep (no verified point yet)";
}

static int expected_hover_unit(const AiCookWorld *w, ActKind kind, int target_unit, int pot) {
    if (kind == ACT_STIR || kind == ACT_REMOVE_DISH) {
        const AiCookObject *st = ai_cooking_object_of(w, AI_COOK_STATION, pot);
        return st ? st->unit : -1;
    }
    return target_unit;
}

static const char *expected_native(ActKind kind) {
    switch (kind) {
    case ACT_PICK_INGREDIENT:
    case ACT_PICK_SEASONING: return "CAMPCMD sub 0 mode 1; object state 9 -> 0; held interface = object +0x3e8";
    case ACT_PLACE_INGREDIENT: return "CAMPCMD sub 15 then sub 2; food state 0 -> 2 toward the cookware; cookware link + placer";
    case ACT_APPLY_SEASONING: return "CAMPCMD sub 15 then sub 2; seasoning state 0 -> 2 toward the cookware, later removed (+50)";
    case ACT_STIR: return "CAMPCMD sub 14 then sub 4 mode 2; station state 14; cookware state 4, level +1";
    case ACT_REMOVE_DISH: return "CAMPCMD sub 14 then sub 5 mode 1; carrier links the food and is held; cookware state 5";
    case ACT_SERVE_DISH: return "CAMPCMD sub 6 mode 2; plate links the food with 3 bites; carrier and cookware state 6";
    case ACT_EAT: return "CAMPCMD sub 8; plate state 7 -> 8, then a bite (sub 7)";
    case ACT_CANCEL_OR_DROP: return "carried object leaves the cursor (dish: carrier state 5 -> 1)";
    default: return "-";
    }
}

static void start_action(const AiCookWorld *w, int seat, ActKind kind, int slot, int target_unit, int pot, int recipient,
                         int advances, const char *why) {
    Agent *a = &agents[seat];
    Action *x = &a->act;
    const AiCookSeat *s = &w->seats[seat];
    memset(x, 0, sizeof(*x));
    x->kind = kind;
    x->advances = advances;
    x->slot = slot;
    x->target_unit = target_unit;
    x->pot = pot;
    x->recipient = recipient;
    x->context = ai_cooking_seat_carry(w, seat, &x->food_unit);
    if (slot >= 0 && x->food_unit < 0) x->food_unit = a->dish[slot].food_unit;
    x->hover_unit = expected_hover_unit(w, kind, target_unit, pot);
    const AiCookObject *t = ai_cooking_object_by_unit(w, target_unit);
    x->item = t ? t->item : -1;
    x->last_hover = -2;
    x->corr = ++corr_next;
    x->start_x = s->x;
    x->start_y = s->y;
    x->hold_target = random_between(a, a->profile->hold_min, a->profile->hold_max);
    if (kind == ACT_CANCEL_OR_DROP) {
        x->hover_unit = -1;
        x->aim_x = s->x + (float)random_between(a, -40, 40);
        x->aim_y = s->y < 0 ? s->y + 200.0f : s->y - 200.0f;
        x->aim_source = "empty table area";
    } else {
        aim_for(w, a, x);
    }
    const float d = distance_to(s, x->aim_x, x->aim_y);
    x->direct_distance = d;
    x->use_wp = x->context == AI_COOK_CARRY_NONE && d > CURVE_MIN && a->profile->curve_percent > 0;
    if (x->use_wp) {
        const float mx = (s->x + x->aim_x) * 0.5f, my = (s->y + x->aim_y) * 0.5f;
        const float bend = d * (float)random_between(a, a->profile->curve_percent / 2, a->profile->curve_percent) / 100.0f;
        const float sign = chance(a, 50) ? 1.0f : -1.0f;
        x->wp_x = mx - (x->aim_y - s->y) / d * bend * sign;
        x->wp_y = my + (x->aim_x - s->x) / d * bend * sign;
    }
    x->phase = PH_MOVE;
    ++a->summary.requested;
    snprintf(a->final_action, sizeof(a->final_action), "%s", kActNames[kind]);
    {
        const Dish *dish = slot >= 0 ? &a->dish[slot] : NULL;
        const int item = dish && dish_active(dish) ? dish->item : slot >= 0 ? a->planned_item[slot] : -1;
        const int estimate = dish && dish_active(dish) ? dish_remaining(dish) + REMOVE_FRAMES + SERVE_FRAMES : item > 0 ? new_dish_frames(a, item) : 0;
        Json p = {0};
        jadd(&p, "slot", "%d", slot);
        jadd(&p, "planned_ingredient", "%d", slot >= 0 ? a->planned_unit[slot] : -1);
        jadd(&p, "planned_cookware", "%d", dish && dish_active(dish) ? dish->pot : slot >= 0 ? a->reserved_pot[slot] : pot);
        jadd(&p, "planned_seasoning", "%d", kind == ACT_PICK_SEASONING || kind == ACT_APPLY_SEASONING ? target_unit : -1);
        jadd(&p, "planned_recipient", "%d", a->planned_recipient);
        jadd(&p, "estimated_completion_frames", "%d", estimate);
        jadd(&p, "time_margin_frames", "%d", w->frames_left - estimate);
        emit(seat, "PLAN", &p, NULL);
    }
    Json j = {0};
    jadd(&j, "target_unit", "%d", target_unit);
    jadd(&j, "item", "%d", x->item);
    jadd(&j, "pot", "%d", pot);
    jadd(&j, "recipient_seat", "%d", recipient);
    jadd(&j, "food_unit", "%d", x->food_unit);
    jstr(&j, "expected_native", expected_native(kind));
    jstr(&j, "why", why);
    jadd(&j, "frames_left", "%d", w->frames_left);
    emit(seat, "NATIVE_ACTION_REQUEST", &j, "%s target unit %d (item %d, pot %d, recipient %d): %s", kActNames[kind],
         target_unit, x->item, pot, recipient, why);
    Json m = {0};
    jadd(&m, "from", "[%.1f,%.1f]", s->x, s->y);
    jadd(&m, "aim", "[%.1f,%.1f]", x->aim_x, x->aim_y);
    jstr(&m, "aim_source", x->aim_source);
    jadd(&m, "distance", "%.1f", d);
    if (x->use_wp) jadd(&m, "waypoint", "[%.1f,%.1f]", x->wp_x, x->wp_y);
    jadd(&m, "search_points", "%d", x->search_count);
    if (x->cache == CACHE_HIT) ++a->summary.cache_hits;
    else if (x->cache == CACHE_CROSS) ++a->summary.cache_cross;
    else ++a->summary.cache_misses;
    const AiCookObject *station = control_of(kind) >= 0 ? ai_cooking_object_of(w, AI_COOK_STATION, pot) : NULL;
    if (station) {
        const float *r = station->control[control_of(kind)];
        jadd(&m, "native_control", "[%.1f,%.1f,%.1f,%.1f]", r[0], r[1], r[2], r[3]);
        jadd(&m, "control_valid", "%d", station->controls_valid);
    }
    emit(seat, "MOVE_REQUESTED", &m, NULL);
    Json h = {0};
    jadd(&h, "expected_unit", "%d", x->hover_unit);
    jstr(&h, "carry_context", kCarryNames[x->context]);
    emit(seat, "HOVER_EXPECTED", &h, NULL);
}

/* The cursor stops about COAST_FRAMES after the stick is released at the speed it had, and its speed only builds while
 * the stick stays pushed: push continuously, release one braking distance early, then correct with single taps. */
static void steer(Agent *a, const AiCookSeat *s, float tx, float ty, int brake, AiCookInput *in) {
    if (a->moved) {
        const float mx = s->x - a->last_x, my = s->y - a->last_y;
        if (fabsf(a->last_sx) > 0.3f && fabsf(mx) > 0.5f) a->wrong_x = (mx > 0) != (a->last_sx > 0) ? a->wrong_x + 1 : 0;
        if (fabsf(a->last_sy) > 0.3f && fabsf(my) > 0.5f) a->wrong_y = (my > 0) != (a->last_sy > 0) ? a->wrong_y + 1 : 0;
        if (a->wrong_x >= 4) a->sign_x = -a->sign_x, a->wrong_x = 0;
        if (a->wrong_y >= 4) a->sign_y = -a->sign_y, a->wrong_y = 0;
    }
    a->last_x = s->x;
    a->last_y = s->y;
    a->moved = 1;
    a->last_sx = a->last_sy = 0.0f;
    const float dx = tx - s->x, dy = ty - s->y, d = hypotf(dx, dy);
    if (d <= ARRIVE) return;
    const float braking = brake ? (a->vel + 1.5f) * COAST_FRAMES : 0.0f;
    if (d <= braking + ARRIVE) {
        if (a->vel >= TAP_SPEED || a->now - a->last_tap < TAP_GAP) return;
        a->last_tap = a->now;
    }
    in->stick_x = dx / d * a->sign_x;
    in->stick_y = dy / d * a->sign_y;
    a->last_sx = dx / d;
    a->last_sy = dy / d;
}

static Result check_result(const AiCookWorld *w, int seat, const char **evidence) {
    Agent *a = &agents[seat];
    Action *x = &a->act;
    int unit = -1;
    const AiCookCarry carry = ai_cooking_seat_carry(w, seat, &unit);
    switch (x->kind) {
    case ACT_PICK_INGREDIENT:
    case ACT_PICK_SEASONING: {
        if ((carry == AI_COOK_CARRY_FOOD || carry == AI_COOK_CARRY_SEASONING) && unit == x->target_unit)
            return *evidence = "object held: own held interface, state 0", RESULT_CONFIRMED;
        if (carry != AI_COOK_CARRY_NONE) return *evidence = "a different object was picked up", RESULT_REJECTED;
        const AiCookObject *t = ai_cooking_object_by_unit(w, x->target_unit);
        if (!t) return *evidence = "the object disappeared", RESULT_REJECTED;
        if (t->state == AI_COOK_FOOD_HELD) return *evidence = "another cursor holds it", RESULT_REJECTED;
        return RESULT_PENDING;
    }
    case ACT_PLACE_INGREDIENT:
    case ACT_APPLY_SEASONING: {
        const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, x->pot);
        const AiCookObject *food = ai_cooking_object_by_unit(w, x->food_unit);
        if (x->kind == ACT_PLACE_INGREDIENT && c && c->linked == x->food_unit && c->placer == seat)
            return *evidence = "cookware links the food, placer is this seat", RESULT_CONFIRMED;
        if (food && food->state == AI_COOK_FOOD_RELEASED) {
            if (c && food->target == c->unit)
                return x->kind == ACT_APPLY_SEASONING ? (*evidence = "seasoning released toward the cookware", RESULT_CONFIRMED)
                                                      : RESULT_PENDING;
            return *evidence = "released toward a different cookware", RESULT_REJECTED;
        }
        if (carry == AI_COOK_CARRY_NONE && (!food || food->state != AI_COOK_FOOD_RELEASED))
            return *evidence = "the cursor let go but the food did not go into the cookware", RESULT_REJECTED;
        return RESULT_PENDING;
    }
    case ACT_STIR: {
        /* A level also rises on its own timer; only the stirring state proves the press stirred. */
        const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, x->pot);
        if (c && c->linked == x->food_unit && c->state == AI_COOK_POT_STIRRING)
            return *evidence = "cookware entered the stirring state (4)", RESULT_CONFIRMED;
        if (carry == AI_COOK_CARRY_DISH) return *evidence = "the press lifted the dish instead", RESULT_REJECTED;
        return RESULT_PENDING;
    }
    case ACT_REMOVE_DISH:
        if (carry == AI_COOK_CARRY_DISH && unit == x->food_unit)
            return *evidence = "own held interface is the carrier linked to the food", RESULT_CONFIRMED;
        if (carry == AI_COOK_CARRY_DISH) return *evidence = "a different dish was lifted", RESULT_REJECTED;
        return RESULT_PENDING;
    case ACT_SERVE_DISH: {
        const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, x->recipient);
        if (p && p->linked == x->food_unit) return *evidence = "plate links the food", RESULT_CONFIRMED;
        const int other = plate_holding(w, x->food_unit);
        if (other >= 0) return *evidence = "the dish went onto another plate", RESULT_REJECTED;
        if (carry != AI_COOK_CARRY_DISH) return *evidence = "the dish left the cursor without reaching the plate", RESULT_REJECTED;
        return RESULT_PENDING;
    }
    case ACT_EAT: {
        const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, seat);
        if (p && (p->state == AI_COOK_PLATE_EATING || p->bites < x->eat_bites || p->linked < 0))
            return *evidence = "plate state 8 or a bite taken", RESULT_CONFIRMED;
        return RESULT_PENDING;
    }
    case ACT_CANCEL_OR_DROP:
        if (carry == AI_COOK_CARRY_NONE) return *evidence = "the cursor carries nothing", RESULT_CONFIRMED;
        return RESULT_PENDING;
    default: return RESULT_PENDING;
    }
}

static int action_timeout(ActKind kind) {
    return kind == ACT_EAT ? EAT_CONFIRM_FRAMES : CONFIRM_FRAMES;
}

static void finish_action(Agent *a) {
    memset(&a->act, 0, sizeof(a->act));
}

static void think_wait(Agent *a, int late_camp) {
    const AiCookProfile *p = a->profile;
    a->wait = late_camp ? p->reaction_min : random_between(a, p->reaction_min, p->reaction_max);
    if (!late_camp && chance(a, p->pause_percent)) a->wait += random_between(a, p->pause_min, p->pause_max);
}

static void advance_step(int seat, const char *how);
static void goto_step(Agent *a, AiCookOp op, int slot);

static void action_metrics(int seat, const char *result) {
    const Agent *a = &agents[seat];
    const Action *x = &a->act;
    const float direct = hypotf(x->aim_x - x->start_x, x->aim_y - x->start_y);
    agents[seat].search_frames += x->search_frames;
    camp_search_frames += x->search_frames;
    Json j = {0};
    jstr(&j, "result", result);
    jadd(&j, "search_frames", "%d", x->search_frames);
    jadd(&j, "total_frames", "%d", x->frames);
    jadd(&j, "acquire_frames", "%d", x->acquire_frames);
    jadd(&j, "travel_frames", "%d", x->travel_frames);
    jadd(&j, "path_distance", "%.0f", x->path_len);
    jadd(&j, "direct_distance", "%.0f", direct);
    jadd(&j, "excess_distance", "%.0f", x->path_len > direct ? x->path_len - direct : 0.0f);
    jadd(&j, "search_rounds", "%d", x->search_rounds);
    jadd(&j, "target_changes", "%d", x->hover_changes);
    jstr(&j, "cache", x->cache == CACHE_HIT ? "hit" : x->cache == CACHE_CROSS ? "cross_context" : x->cache == CACHE_MISS ? "miss" : "none");
    jadd(&j, "hold_frames", "%d", x->hold);
    jadd(&j, "confirm_frames", "%d", x->phase_frames);
    jadd(&j, "context_carry", "\"%s\"", kCarryNames[x->context]);
    emit(seat, "ACTION_METRICS", &j, NULL);
}

static void action_deferred(int seat, const char *reason) {
    Agent *a = &agents[seat];
    Json j = {0};
    jstr(&j, "reason", reason);
    jstr(&j, "deferred_action", kActNames[a->act.kind]);
    jadd(&j, "target_unit", "%d", a->act.target_unit);
    ++a->summary.deferred;
    emit(seat, "ACTION_DEFERRED", &j, "%s deferred before the press: %s", kActNames[a->act.kind], reason);
    finish_action(a);
    a->wait = random_between(a, 6, 14);
}

static void action_confirmed(const AiCookWorld *w, int seat, const char *evidence) {
    Agent *a = &agents[seat];
    Action *x = &a->act;
    Json j = {0};
    jstr(&j, "result", "CONFIRMED");
    jstr(&j, "evidence", evidence);
    jadd(&j, "frames", "%d", x->frames);
    jadd(&j, "hold_frames", "%d", x->hold);
    jadd(&j, "target_unit", "%d", x->target_unit);
    emit(seat, "NATIVE_ACTION_RESULT", &j, NULL);
    ++a->summary.confirmed;
    a->progress_frame = a->now;
    if (a->same_kind == (int)x->kind) a->same_kind = -1, a->same_count = 0, a->backoff_until = 0;
    emit(seat, "NATIVE_ACTION_CONFIRMED", NULL, NULL);
    action_metrics(seat, "confirmed");
    if (x->kind == ACT_PLACE_INGREDIENT) remember_success(x->target_unit, AI_COOK_CARRY_FOOD, x->press_x, x->press_y);
    if (x->kind == ACT_SERVE_DISH) {
        remember_success(x->target_unit, AI_COOK_CARRY_DISH, x->press_x, x->press_y);
        a->summary.serve_frames += (unsigned)x->frames;
        if ((unsigned)x->frames > a->summary.serve_frames_max) a->summary.serve_frames_max = (unsigned)x->frames;
    }
    if (x->kind == ACT_EAT) remember_success(x->target_unit, AI_COOK_CARRY_NONE, x->press_x, x->press_y);
    if (a->recovering) {
        a->recovering = 0;
        ++a->summary.recoveries_ok;
    }
    a->step_failures = 0;
    Json c = {0};
    jstr(&c, "native_action", kActNames[x->kind]);
    jstr(&c, "evidence", evidence);
    jadd(&c, "target_unit", "%d", x->target_unit);
    jadd(&c, "pot", "%d", x->pot);
    jadd(&c, "recipient_seat", "%d", x->recipient);
    jadd(&c, "food_unit", "%d", x->food_unit);
    switch (x->kind) {
    case ACT_PICK_INGREDIENT:
        ++a->summary.picked;
        a->pick_frame = (int)w->frame;
        a->last_item = x->item;
        break;
    case ACT_PICK_SEASONING: break;
    case ACT_PLACE_INGREDIENT: {
        Dish *d = &a->dish[x->slot];
        const AiCookObject *cw = ai_cooking_object_of(w, AI_COOK_COOKWARE, x->pot);
        release_slot(a, x->slot);
        d->phase = DISH_NONE;
        d->pot = x->pot;
        d->food_unit = x->food_unit;
        const AiCookObject *food = ai_cooking_object_by_unit(w, x->food_unit);
        d->item = food ? food->item : a->planned_item[x->slot];
        d->level = cw ? cw->level : 0;
        d->level_frame = d->placed_frame = (int)w->frame;
        d->pick_frame = a->pick_frame;
        d->can_stir = stirs_in_flow(a);
        d->est_best = ready_frames_mode(d->item, EST_BEST);
        d->est_conservative = ready_frames_mode(d->item, EST_CONSERVATIVE);
        d->est_expected = d->can_stir ? ready_frames_mode(d->item, EST_EXPECTED) : d->est_conservative;
        d->est_ready = d->est_expected;
        d->est_total = new_dish_frames(a, d->item);
        {
            Json e = {0};
            jadd(&e, "item", "%d", d->item);
            jstr(&e, "dish", ai_cook_dish_name(d->item, ai_cook_cookware_variant(x->pot)));
            jadd(&e, "ready_best_frames", "%d", d->est_best);
            jadd(&e, "ready_expected_frames", "%d", d->est_expected);
            jadd(&e, "ready_conservative_frames", "%d", d->est_conservative);
            jadd(&e, "stir_probability", "%.2f", (double)stir_probability());
            jadd(&e, "frames_left", "%d", w->frames_left);
            jadd(&e, "total_expected_frames", "%d", d->est_total);
            emit(seat, "ESTIMATED_COMPLETION", &e, NULL);
        }
        d->season_unit = d->season_item = -1;
        d->season_mask = 0;
        d->season_block_until = 0;
        d->variant = ai_cook_cookware_variant(x->pot);
        d->recipient = -1;
        d->intended_recipient = a->plan[x->slot].valid ? a->plan[x->slot].recipient : -1;
        d->plan_rank = a->plan[x->slot].valid ? a->plan[x->slot].rank : 0;
        const unsigned present = seasonings_on_table(w);
        d->seasonings_wanted = want_seasonings(a, present);
        a->plan[x->slot].valid = a->plan[x->slot].made = 0;
        a->reserved_pot[x->slot] = -1;
        a->planned_unit[x->slot] = -1;
        a->last_pot = x->pot;
        ++a->summary.placed;
        ++a->recipes.prepared;
        ++a->recipes.cookware_used[d->variant];
        if (ai_cook_special_ingredient(d->item, w->camp)) ++a->recipes.special_used;
        else ++a->recipes.common_used;
        if (d->item >= 0 && d->item < (int)(sizeof(camp_item_count) / sizeof(camp_item_count[0]))) ++camp_item_count[d->item];
        set_dish_phase(seat, x->slot, DISH_COOKING, evidence);
        jadd(&c, "cookware_owner", "%d", seat);
        jadd(&c, "seasonings_planned", "%d", d->seasonings_wanted);
        {
            int order[AI_COOK_SEASONING_TYPES];
            const int types = ai_cook_seasoning_order(food_of(d->item), present, order);
            char names[120];
            size_t n = 0;
            names[0] = 0;
            for (int i = 0; i < types && i < d->seasonings_wanted; ++i)
                n += (size_t)snprintf(names + n, sizeof(names) - n, "%s%s", i ? ", " : "", ai_cook_seasoning_name(AI_COOK_FIRST_SEASONING + order[i]));
            Json k = {0};
            jadd(&k, "pot", "%d", d->pot);
            jadd(&k, "item", "%d", d->item);
            jadd(&k, "seasonings_wanted", "%d", d->seasonings_wanted);
            jadd(&k, "seasonings_on_table", "%d", types);
            jstr(&k, "order", names);
            unsigned mask = 0;
            for (int i = 0; i < types && i < d->seasonings_wanted; ++i) mask |= 1u << order[i];
            jadd(&k, "expected_quality", "%.2f", (double)ai_cook_quality(food_of(d->item), AI_COOK_BEST_LEVEL, mask));
            emit(seat, "SEASONING_PLAN", &k, "seasoning plan for %s: %d of %d on the table (%s)",
                 ai_cook_dish_name(d->item, d->variant), d->seasonings_wanted, types, names[0] ? names : "none");
        }
        break;
    }
    case ACT_APPLY_SEASONING: {
        Dish *d = &a->dish[x->slot];
        const AiCookObject *so = ai_cooking_object_by_unit(w, x->food_unit);
        d->season_unit = x->food_unit;
        d->season_item = so ? so->item : -1;
        d->season_frame = (int)w->frame;
        a->planned_unit[x->slot] = -1;
        jstr(&c, "stage", "RELEASED_TOWARD_COOKWARE (SEASONING_APPLIED needs the game's consumption)");
        break;
    }
    case ACT_STIR:
        ++a->dish[x->slot].stirs;
        if (a->dish[x->slot].level >= 0 && a->dish[x->slot].level < 3) a->dish[x->slot].stirred_levels |= 1 << a->dish[x->slot].level;
        ++a->summary.stirs_accepted;
        break;
    case ACT_REMOVE_DISH: {
        ++a->summary.removed;
        const Dish *lifted = &a->dish[x->slot];
        if (lifted->level >= 0 && lifted->level <= AI_COOK_LEVEL_DONE) {
            ++a->removed_at_level[lifted->level];
            ++removed_at_level[lifted->level];
        }
        if (lifted->level == AI_COOK_BEST_LEVEL) level3_confirmed = 1;
        Json o = {0};
        jstr(&o, "phase", "lifted");
        jadd(&o, "item", "%d", lifted->item);
        jadd(&o, "level", "%d", lifted->level);
        jadd(&o, "frames_after_level3", "%d", lifted->level == AI_COOK_BEST_LEVEL ? (int)w->frame - lifted->level3_frame : -1);
        jadd(&o, "level3_window_left", "%d", lifted->level == AI_COOK_BEST_LEVEL ? level_frames(lifted->item, 2) - ((int)w->frame - lifted->level3_frame) : -1);
        jadd(&o, "seasonings_applied", "%d", lifted->seasonings);
        jadd(&o, "lift_failures", "%d", lifted->lift_failures);
        emit(seat, "OPTIMAL_REMOVAL_WINDOW", &o, "dish %d lifted at level %d", lifted->food_unit, lifted->level);
        set_dish_phase(seat, x->slot, DISH_CARRIED, evidence);
        break;
    }
    case ACT_SERVE_DISH:
        ++a->summary.served;
        if (x->recipient >= 0 && x->recipient < AI_COOK_SEATS) {
            ++a->summary.served_to[x->recipient];
            a->repeat_recipient = a->last_recipient == x->recipient ? a->repeat_recipient + 1 : 1;
            a->last_recipient = x->recipient;
        }
        a->planned_recipient = -1;
        served_any = 1;
        if (x->slot >= 0 && a->dish[x->slot].phase != DISH_NONE) {
            Json t = {0};
            const Dish *served = &a->dish[x->slot];
            jadd(&t, "item", "%d", served->item);
            jadd(&t, "estimated_cycle_frames", "%d", served->est_total);
            jadd(&t, "actual_cycle_frames", "%d", (int)w->frame - served->pick_frame);
            emit(seat, "DISH_TIMING", &t, "dish served after %d frames (estimated %d)", (int)w->frame - served->pick_frame,
                 served->est_total);
            a->dish[x->slot].recipient = x->recipient;
            set_dish_phase(seat, x->slot, DISH_PLATE_FILLED, evidence);
        }
        jadd(&c, "plate_owner", "%d", x->recipient);
        break;
    case ACT_EAT: ++a->summary.eat_clicks; break;
    default: break;
    }
    emit(seat, "CONFIRM", &c, "%s confirmed: %s (unit %d, pot %d, recipient %d, %d frames)", kActNames[x->kind], evidence,
         x->target_unit, x->pot, x->recipient, x->frames);
    const int advances = x->advances;
    finish_action(a);
    think_wait(a, late(a));
    if (advances) advance_step(seat, "native action confirmed");
}

static void record_served(const AiCookWorld *w, int seat, const Dish *d, int recipient) {
    Agent *a = &agents[seat];
    const AiCookFood *food = food_of(d->item);
    const float quality = ai_cook_quality(food, d->level, d->season_mask);
    int bonus[AI_COOK_BONUS_KINDS];
    ai_cook_dish_bonuses(food, d->variant, quality, bonus);
    ++a->recipes.completed;
    ++a->recipes.served_dishes;
    if (d->intended_recipient == recipient) ++a->recipes.intended_matched;
    if (d->plan_rank == 0) ++a->recipes.top_completed;
    a->recipes.prep_frames += (unsigned)((int)w->frame - d->pick_frame);
    if (recipient >= 0 && recipient < AI_COOK_SEATS) {
        for (int k = 0; k < AI_COOK_BONUS_KINDS; ++k) {
            estimated_bonus[recipient][k] += bonus[k];
            a->recipes.estimated[k] += bonus[k];
        }
        plate_cook[recipient] = seat;
        plate_item[recipient] = d->item;
        plate_variant[recipient] = d->variant;
        plate_quality[recipient] = quality;
    }
    Json j = {0};
    jadd(&j, "item", "%d", d->item);
    jstr(&j, "dish", ai_cook_dish_name(d->item, d->variant));
    jadd(&j, "recipient_seat", "%d", recipient);
    jadd(&j, "level", "%d", d->level);
    jadd(&j, "seasonings_applied", "%u", d->season_mask);
    jadd(&j, "quality", "%.2f", (double)quality);
    jbonus(&j, "bonus_percent", bonus, 1);
    jstr(&j, "source", ai_cook_bonus_source_name(AI_COOK_BONUS_ESTIMATED));
    jstr(&j, "note", "expected from the game's formula; not received until the plate is eaten");
    emit(seat, "BONUS_ESTIMATE", &j, "%s served to seat %d: expected %d/%d/%d/%d%% at quality %.2f (estimate)",
         ai_cook_dish_name(d->item, d->variant), recipient, bonus[0], bonus[1], bonus[2], bonus[3], (double)quality);
    {
        Json c = {0};
        jadd(&c, "item", "%d", d->item);
        jstr(&c, "dish", ai_cook_dish_name(d->item, d->variant));
        jadd(&c, "level_lifted", "%d", d->level);
        jadd(&c, "ready_best_frames", "%d", d->est_best);
        jadd(&c, "ready_expected_frames", "%d", d->est_expected);
        jadd(&c, "ready_conservative_frames", "%d", d->est_conservative);
        jadd(&c, "level3_reached_after_frames", "%d", d->level3_frame > 0 ? d->level3_frame - d->placed_frame : -1);
        jadd(&c, "stirs", "%d", d->stirs);
        jadd(&c, "estimated_total_frames", "%d", d->est_total);
        jadd(&c, "actual_total_frames", "%d", (int)w->frame - d->pick_frame);
        jadd(&c, "seasonings", "%d", d->seasonings);
        jadd(&c, "expected_quality", "%.2f", (double)ai_cook_quality(food, AI_COOK_BEST_LEVEL, d->season_mask));
        jadd(&c, "actual_quality", "%.2f", (double)quality);
        jadd(&c, "frames_left_when_served", "%d", w->frames_left);
        emit(seat, "ACTUAL_COMPLETION", &c, NULL);
    }
    if (a->profile_id == AI_COOK_GOURMET_PROFILE) {
        Json g = {0};
        jadd(&g, "item", "%d", d->item);
        jstr(&g, "dish", ai_cook_dish_name(d->item, d->variant));
        jadd(&g, "special", "%d", ai_cook_special_ingredient(d->item, w->camp));
        jadd(&g, "was_top_ranked", "%d", d->plan_rank == 0);
        jadd(&g, "level", "%d", d->level);
        jadd(&g, "seasonings", "%d", d->seasonings);
        jadd(&g, "recipient_seat", "%d", recipient);
        emit(seat, "GOURMET_RECIPE_COMPLETED", &g, "Gourmet dish %s served to seat %d (level %d, %d seasonings)",
             ai_cook_dish_name(d->item, d->variant), recipient, d->level, d->seasonings);
    }
}

static void recover(int seat, const char *strategy, const char *detail) {
    Agent *a = &agents[seat];
    ++a->summary.recoveries;
    Json j = {0};
    jstr(&j, "strategy", strategy);
    jstr(&j, "detail", detail);
    emit(seat, "RECOVER", &j, "%s: %s", strategy, detail);
}

static int handler_action(ActKind kind) {
    return kind == ACT_STIR || kind == ACT_REMOVE_DISH || kind == ACT_SERVE_DISH || kind == ACT_EAT;
}

static int action_key(const Action *x) {
    return x->kind == ACT_SERVE_DISH || x->kind == ACT_EAT ? 100 + x->recipient : x->pot;
}

static const char *failure_category(const Agent *a, const Action *x) {
    if (!x->latch_seen) return "INPUT_NOT_CONSUMED";
    if (a->click_frame < x->press_now) return "WRONG_INTERACTION_TARGET";
    if (a->click_accepted) return "NATIVE_ACTION_REJECTED";
    if (strstr(a->click_branch, "level")) return "STIR_NOT_READY";
    if (strstr(a->click_branch, "point")) return "WRONG_INTERACTION_TARGET";
    if (strstr(a->click_branch, "owner")) return "CPU_SEAT_REJECTED";
    return "NATIVE_STATE_MISMATCH";
}

/* A refused lift is retried on the same dish shortly after; only a lift refused without a seasoning in transit counts
 * against level-3 lifting, and the whole camp falls back to level 4 only if no level-3 lift was ever accepted. */
static void note_lift_failure(int seat, int slot) {
    Agent *a = &agents[seat];
    Dish *d = &a->dish[slot];
    if (!cur) return;
    const int transient = d->season_unit >= 0 || (int)cur->frame < d->season_settle_until + SEASON_SETTLE_FRAMES;
    d->lift_block_until = (int)cur->frame + LIFT_RETRY_FRAMES;
    if (d->level != AI_COOK_BEST_LEVEL) return;
    if (!transient) ++d->lift_failures;
    Json j = {0};
    jstr(&j, "phase", "lift_refused");
    jadd(&j, "item", "%d", d->item);
    jadd(&j, "level", "%d", d->level);
    jstr(&j, "cause", transient ? "seasoning in transit: retried after the cookware settles" : "no native lift accepted at level 3");
    jadd(&j, "dish_lift_failures", "%d", d->lift_failures);
    jadd(&j, "camp_level3_confirmed", "%d", level3_confirmed);
    jadd(&j, "level3_window_left", "%d", level_frames(d->item, 2) - ((int)cur->frame - d->level_frame));
    emit(seat, "OPTIMAL_REMOVAL_WINDOW", &j, "level-3 lift of dish %d refused (%s); %d refusals on this dish", d->food_unit,
         transient ? "seasoning in transit" : "no seasoning pending", d->lift_failures);
    if (!transient && !level3_confirmed && removal_level < AI_COOK_LEVEL_DONE && ++level3_failures >= LIFT_CAMP_FAILURES) {
        removal_level = AI_COOK_LEVEL_DONE;
        Json f = {0};
        jadd(&f, "failures", "%d", level3_failures);
        jstr(&f, "result", "no level-3 lift was accepted in this camp; lifting at level 4 for the rest of it");
        emit(seat, "REMOVAL_LEVEL_FALLBACK", &f, "level-3 removal never accepted (%d refusals); falling back to level 4 (quality x0.3)",
             level3_failures);
    }
}

static void action_failed(const AiCookWorld *w, int seat, const char *reason, int avoid_target) {
    Agent *a = &agents[seat];
    Action *x = &a->act;
    const char *evidence = NULL;
    if (x->phase >= PH_RELEASE && check_result(w, seat, &evidence) == RESULT_CONFIRMED) {
        action_confirmed(w, seat, evidence);
        return;
    }
    ++a->summary.failures;
    ++a->step_failures;
    a->recovering = 1;
    a->wasted_frames += x->search_frames;
    camp_wasted_frames += x->search_frames;
    if (x->kind == ACT_REMOVE_DISH && x->slot >= 0 && x->phase >= PH_RELEASE) note_lift_failure(seat, x->slot);
    action_metrics(seat, "failed");
    Json j = {0};
    jstr(&j, "reason", reason);
    jstr(&j, "phase", kPhaseNames[x->phase]);
    jadd(&j, "target_unit", "%d", x->target_unit);
    jadd(&j, "expected_hover", "%d", x->hover_unit);
    jadd(&j, "actual_hover", "%d", w->seats[seat].hover_unit);
    jadd(&j, "aim", "[%.1f,%.1f]", x->aim_x, x->aim_y);
    jstr(&j, "aim_source", x->aim_source);
    jadd(&j, "press_consumed", "%d", x->latch_seen);
    jadd(&j, "release_consumed", "%d", x->release_seen);
    jadd(&j, "step_failures", "%d", a->step_failures);
    emit(seat, "FAIL", &j, "%s failed: %s (target %d, hover %d expected %d, aim (%.0f,%.0f) from %s)", kActNames[x->kind],
         reason, x->target_unit, w->seats[seat].hover_unit, x->hover_unit, x->aim_x, x->aim_y, x->aim_source);
    if (x->kind == ACT_CANCEL_OR_DROP) {
        a->drop_blocked_until = a->now + 4 * STUCK_CARRY_FRAMES;
        a->carry_since = a->now;
        recover(seat, "KEEP_CARRYING", "letting go is not confirmed by the game; the carried object stays with its cursor and is "
                                       "delivered by the flow instead");
    } else if (handler_action(x->kind) && x->phase >= PH_RELEASE) {
        const int key = action_key(x);
        a->same_count = a->same_kind == (int)x->kind && a->same_pot == key ? a->same_count + 1 : 1;
        a->same_kind = (int)x->kind;
        a->same_pot = key;
        const char *category = failure_category(a, x);
        Json k = {0};
        jstr(&k, "category", category);
        jstr(&k, "handler_branch", a->click_frame >= x->press_now ? a->click_branch : "not entered");
        jadd(&k, "same_failures", "%d", a->same_count);
        emit(seat, "FAIL_DIAGNOSIS", &k, "%s on %d: %s (handler: %s), %d in a row", kActNames[x->kind], key, category,
             a->click_frame >= x->press_now ? a->click_branch : "not entered", a->same_count);
        if (a->same_count >= SAME_FAILURE_BACKOFF) {
            a->backoff_until = a->now + BACKOFF_FRAMES * (a->same_count - SAME_FAILURE_BACKOFF + 1);
            recover(seat, "BACK_OFF", "the same action failed repeatedly; no more presses on it until the backoff ends");
        } else if (a->same_count >= SAME_FAILURE_ESCALATE) {
            recover(seat, "EXACT_CONTROL_CENTER", "next attempt aims at the exact centre of the native control");
        } else {
            recover(seat, category, "retrying with a new point inside the native control");
        }
    } else if (!x->latch_seen && x->phase >= PH_RELEASE) {
        recover(seat, "INPUT_NOT_CONSUMED", "the cursor never latched the confirm; retrying with a fresh press");
    } else if (avoid_target && x->target_unit >= 0) {
        mark_inaccessible(seat, x->target_unit, reason, x->search_frames > 0 ? x->search_frames : x->frames);
        recover(seat, "CHOOSE_ANOTHER_TARGET", "this object stays unavailable to the companion for a while; the step plans again from the native state");
        if (x->kind == ACT_PICK_INGREDIENT || x->kind == ACT_PICK_SEASONING) a->planned_unit[x->slot < 0 ? 0 : x->slot] = -1;
        if (x->kind == ACT_PLACE_INGREDIENT && x->slot >= 0) a->reserved_pot[x->slot] = -1;
        if (x->kind == ACT_SERVE_DISH) a->planned_recipient = -1;
    } else {
        recover(seat, "REEVALUATE_GEOMETRY", "aiming again from the verified hover points and a new search pattern");
    }
    finish_action(a);
    a->wait = random_between(a, 10, 30);
}

/* An occupied plate is a recipient problem, not a geometry one: the carried dish is kept and the recipient is chosen again
 * from the participants whose plates are free. */
static void plate_busy_replan(const AiCookWorld *w, int seat, const char *why) {
    Agent *a = &agents[seat];
    Json j = {0};
    jadd(&j, "recipient_seat", "%d", a->act.recipient);
    jstr(&j, "reason", why);
    jadd(&j, "plate_state", "%d", ai_cooking_object_of(w, AI_COOK_PLATE, a->act.recipient) ? ai_cooking_object_of(w, AI_COOK_PLATE, a->act.recipient)->state : -1);
    jadd(&j, "movement_frames_before", "%d", a->act.frames);
    ++serve_busy_replans;
    emit(seat, "PLATE_BUSY_REPLAN", &j, "plate of seat %d is not free (%s); choosing the recipient again with the dish kept", a->act.recipient, why);
    a->planned_recipient = -1;
    finish_action(a);
    a->wait = random_between(a, 4, 10);
}

/* An ingredient or seasoning stands where its touch point says and is found within a second or two; cookware and plates
 * have no known point until the hover reports one, so their search may sweep longer. */
static int search_budget(ActKind kind) {
    switch (kind) {
    case ACT_PICK_INGREDIENT:
    case ACT_PICK_SEASONING: return SEARCH_FRAMES_PICK;
    case ACT_PLACE_INGREDIENT:
    case ACT_APPLY_SEASONING:
    case ACT_SERVE_DISH: return SEARCH_FRAMES_PLACE;
    default: return SEARCH_FRAMES_OTHER;
    }
}

/* A learned point that did not produce the hover is dropped once and the object's own touch point is tried. */
static int retarget_to_touch(const AiCookWorld *w, Agent *a, Action *x, int seat, int hover) {
    if (x->retargeted || (x->cache != CACHE_HIT && x->cache != CACHE_CROSS)) return 0;
    const AiCookObject *t = ai_cooking_object_by_unit(w, x->hover_unit);
    if (!t || !t->positioned || hypotf(t->touch_x - x->aim_x, t->touch_y - x->aim_y) < 25.0f) return 0;
    Json j = {0};
    jadd(&j, "expected_unit", "%d", x->hover_unit);
    jadd(&j, "actual_unit", "%d", hover);
    jadd(&j, "distrusted_point", "[%.1f,%.1f]", x->aim_x, x->aim_y);
    jadd(&j, "touch_point", "[%.1f,%.1f]", t->touch_x, t->touch_y);
    emit(seat, "HOVER_POINT_DISTRUSTED", &j, "learned point (%.0f,%.0f) did not hover unit %d; aiming at its touch point (%.0f,%.0f)",
         x->aim_x, x->aim_y, x->hover_unit, t->touch_x, t->touch_y);
    distrust_point(x->hover_unit, x->aim_x, x->aim_y);
    x->retargeted = 1;
    x->arrive_frames = 0;
    x->aim_x = t->touch_x;
    x->aim_y = t->touch_y;
    x->aim_source = "native touch point (the verified point failed)";
    x->cache = CACHE_MISS;
    x->use_wp = 0;
    x->search_count = 0;
    (void)a;
    return 1;
}

static void search_exhausted(const AiCookWorld *w, int seat, const char *reason) {
    Agent *a = &agents[seat];
    Action *x = &a->act;
    Json j = {0};
    jadd(&j, "target_unit", "%d", x->target_unit);
    jstr(&j, "target_action", kActNames[x->kind]);
    jadd(&j, "frames_searching", "%d", x->search_frames);
    jadd(&j, "search_rounds", "%d", x->search_rounds);
    jadd(&j, "hover_changes", "%d", x->hover_changes);
    jstr(&j, "aim_source", x->aim_source);
    jstr(&j, "reason", reason);
    emit(seat, "TARGET_SEARCH_EXHAUSTED", &j, "%s: unit %d not reached after %d search frames", kActNames[x->kind], x->target_unit,
         x->search_frames);
    const int object_target = x->kind == ACT_PICK_INGREDIENT || x->kind == ACT_PICK_SEASONING || x->kind == ACT_PLACE_INGREDIENT ||
                              x->kind == ACT_SERVE_DISH;
    if (!object_target) {
        const int key = action_key(x);
        a->same_count = a->same_kind == (int)x->kind && a->same_pot == key ? a->same_count + 1 : 1;
        a->same_kind = (int)x->kind;
        a->same_pot = key;
        if (a->same_count >= 2) a->backoff_until = a->now + BACKOFF_FRAMES;
    }
    action_failed(w, seat, reason, object_target);
}

/* A carried seasoning is applied only while that still leaves the dish perfect; at the cookware the remaining acceptance
 * time is all that counts. */
static int seasoning_still_fits(const AiCookWorld *w, int seat, const Dish *d, int at_cookware) {
    if (d->phase != DISH_COOKING) return 1;
    return (at_cookware ? SEASON_APPLY_FRAMES / 2 + SEASON_CONSUME_FRAMES : season_apply_frames(w, seat, d)) <= dish_deadline(d);
}

static void cancel_seasoning(const AiCookWorld *w, int seat, int slot) {
    Agent *a = &agents[seat];
    Dish *d = &a->dish[slot];
    int unit = -1;
    ai_cooking_seat_carry(w, seat, &unit);
    Json j = {0};
    jadd(&j, "seasoning_unit", "%d", unit);
    jadd(&j, "item", "%d", d->item);
    jadd(&j, "level", "%d", d->level);
    jadd(&j, "needed_frames", "%d", season_apply_frames(w, seat, d));
    jadd(&j, "window_left_frames", "%d", dish_deadline(d));
    jstr(&j, "mechanism", "the cursor puts the seasoning down on empty table (the same release the flow uses for other carried objects)");
    emit(seat, "SEASONING_CANCELLED", &j, "carried seasoning %d put down: applying it would overcook dish %d", unit, d->food_unit);
    d->seasonings_wanted = d->seasonings;
    d->seasoning_skipped = 1;
    finish_action(a);
    start_action(w, seat, ACT_CANCEL_OR_DROP, slot, unit, -1, -1, 0, "optional seasoning no longer fits before the dish overcooks");
}

static int point_ready(const AiCookWorld *w, int seat, const Action *x, int hover) {
    if (hover != x->hover_unit) return 0;
    if (x->kind == ACT_STIR && x->slot >= 0 && !stir_allowed(w, &agents[seat].dish[x->slot])) return 0;
    const int control = control_of(x->kind);
    const AiCookObject *station = control >= 0 ? ai_cooking_object_of(w, AI_COOK_STATION, x->pot) : NULL;
    return !station || !station->controls_valid || inside_control(station, control, w->seats[seat].x, w->seats[seat].y);
}

static void run_action(const AiCookWorld *w, int seat, AiCookInput *in) {
    Agent *a = &agents[seat];
    Action *x = &a->act;
    const AiCookSeat *s = &w->seats[seat];
    ++x->frames;
    ++x->phase_frames;
    const int hover = s->hover_unit;
    x->hover_stable = hover == x->last_hover ? x->hover_stable + 1 : 0;
    if (hover != x->last_hover && x->phase <= PH_SETTLE && x->last_hover != -2) {
        Json j = {0};
        jadd(&j, "expected_unit", "%d", x->hover_unit);
        jadd(&j, "actual_unit", "%d", hover);
        jadd(&j, "cursor", "[%.1f,%.1f]", s->x, s->y);
        emit(seat, "HOVER_ACTUAL", &j, NULL);
        ++x->hover_changes;
    }
    x->last_hover = hover;
    x->path_len += hypotf(s->x - x->prev_x, s->y - x->prev_y);
    x->prev_x = s->x, x->prev_y = s->y;
    if (x->phase == PH_MOVE || x->phase == PH_SEARCH) ++x->travel_frames;
    if (!x->moved_seen && (fabsf(s->x - x->start_x) > 0.5f || fabsf(s->y - x->start_y) > 0.5f)) {
        x->moved_seen = 1;
        Json j = {0};
        jadd(&j, "after_frames", "%d", x->frames);
        jadd(&j, "cursor", "[%.1f,%.1f]", s->x, s->y);
        emit(seat, "MOVE_CONSUMED", &j, NULL);
    }
    if (x->phase <= PH_SETTLE) {
        const AiCookObject *t = ai_cooking_object_by_unit(w, x->target_unit);
        const char *invalid = NULL;
        int carry_unit = -1;
        const AiCookCarry carry = ai_cooking_seat_carry(w, seat, &carry_unit);
        switch (x->kind) {
        case ACT_PICK_INGREDIENT:
        case ACT_PICK_SEASONING:
            if (!ingredient_free(t)) invalid = "the ingredient is no longer free";
            else if (human_hovers(w, x->target_unit)) invalid = "the player's cursor is on it";
            else if (carry != AI_COOK_CARRY_NONE) invalid = "the cursor already carries something";
            break;
        case ACT_PLACE_INGREDIENT:
            if (ai_cooking_pot_state(w, x->pot) != AI_COOK_POT_AVAILABLE) invalid = "the cookware is no longer available";
            else if (carry != AI_COOK_CARRY_FOOD) invalid = "the food is no longer held";
            break;
        case ACT_APPLY_SEASONING:
            if (carry != AI_COOK_CARRY_SEASONING) invalid = "the seasoning is no longer held";
            else if (ai_cooking_pot_state(w, x->pot) != AI_COOK_POT_IN_USE) invalid = "the dish is no longer cooking";
            else if (x->slot >= 0 && x->phase < PH_PRESS && a->now >= a->drop_blocked_until &&
                     !seasoning_still_fits(w, seat, &a->dish[x->slot], x->phase == PH_SETTLE)) {
                cancel_seasoning(w, seat, x->slot);
                return;
            }
            break;
        case ACT_STIR:
            if (x->slot < 0 || !stir_allowed(w, &a->dish[x->slot])) invalid = "the cookware no longer allows a stir";
            break;
        case ACT_REMOVE_DISH:
            if (x->slot < 0 || !removal_allowed(w, &a->dish[x->slot])) invalid = "the dish is no longer removable";
            break;
        case ACT_SERVE_DISH: {
            const char *why = NULL;
            if (carry != AI_COOK_CARRY_DISH) invalid = "the dish is no longer carried";
            else if (!plate_eligible(w, seat, x->recipient, &why)) {
                plate_busy_replan(w, seat, why);
                return;
            }
            break;
        }
        case ACT_EAT: {
            const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, seat);
            if (!p || p->state != AI_COOK_PLATE_EAT_READY || p->bites <= 0) invalid = "the plate is not ready to eat";
            else if (carry != AI_COOK_CARRY_NONE) invalid = "the cursor carries something";
            break;
        }
        default: break;
        }
        if (!invalid && x->kind == ACT_PICK_SEASONING && x->phase <= PH_SETTLE) {
            for (int k = 0; k < SLOTS; ++k) {
                const Dish *dish = &a->dish[k];
                if (!dish_active(dish) || !dish->can_stir || !stir_allowed(w, dish) || backed_off(a, ACT_STIR, dish->pot)) continue;
                a->dish[x->slot >= 0 ? x->slot : k].season_block_until = a->now + 90;
                action_deferred(seat, "a stir window opened; the optional seasoning waits");
                goto_step(a, AI_COOK_OP_MONITOR_COOKING, -1);
                return;
            }
        }
        if (invalid && (x->kind == ACT_STIR || x->kind == ACT_REMOVE_DISH)) {
            action_deferred(seat, invalid);
            return;
        }
        if (invalid) {
            Json j = {0};
            jadd(&j, "target_unit", "%d", x->target_unit);
            jstr(&j, "reason", invalid);
            emit(seat, "TARGET_REJECTED", &j, "target %d dropped before the press: %s", x->target_unit, invalid);
            action_failed(w, seat, invalid, x->kind == ACT_PICK_INGREDIENT || x->kind == ACT_PICK_SEASONING);
            return;
        }
    }
    switch (x->phase) {
    case PH_MOVE:
    case PH_SEARCH: {
        if (x->hover_unit >= 0 && point_ready(w, seat, x, hover) && x->hover_stable >= HOVER_STABLE &&
            (distance_to(s, x->aim_x, x->aim_y) <= STOP_NEAR || x->hover_stable >= READY_PATIENCE || x->phase == PH_SEARCH)) {
            x->phase = PH_SETTLE;
            x->phase_frames = 0;
            x->acquire_frames = x->frames;
            x->settle = x->context == AI_COOK_CARRY_NONE ? random_between(a, a->profile->settle_min, a->profile->settle_max)
                                                          : random_between(a, CARRY_SETTLE_MIN, CARRY_SETTLE_MAX);
            return;
        }
        if (x->kind == ACT_CANCEL_OR_DROP && hover < 0 && (x->hover_stable >= HOVER_STABLE + 2 || distance_to(s, x->aim_x, x->aim_y) < DROP_ARRIVE)) {
            x->phase = PH_SETTLE;
            x->settle = 2;
            return;
        }
        if (x->phase == PH_SEARCH) ++x->search_frames;
        if (x->phase == PH_SEARCH && x->phase_frames > search_budget(x->kind)) {
            search_exhausted(w, seat, "the targeting budget ran out without the native hover");
            return;
        }
        if (x->frames > MOVE_LIMIT + search_budget(x->kind)) {
            search_exhausted(w, seat, "the native hover never reported the target");
            return;
        }
        if (!x->excess_logged && x->travel_frames > EXCESS_TRAVEL_FRAMES && x->path_len > 3.0f * x->direct_distance + 300.0f) {
            x->excess_logged = 1;
            Json j = {0};
            jadd(&j, "path_distance", "%.0f", x->path_len);
            jadd(&j, "direct_distance", "%.0f", x->direct_distance);
            jadd(&j, "travel_frames", "%d", x->travel_frames);
            jadd(&j, "target_unit", "%d", x->target_unit);
            emit(seat, "EXCESS_TRAVEL", &j, "travelled %.0f units for a %.0f unit trip towards unit %d", x->path_len, x->direct_distance,
                 x->target_unit);
        }
        float tx = x->aim_x, ty = x->aim_y;
        if (x->phase == PH_SEARCH) {
            if (x->search_index >= x->search_count) {
                search_exhausted(w, seat, "the search pattern was exhausted without the native hover");
                return;
            }
            tx = x->search_x[x->search_index];
            ty = x->search_y[x->search_index];
        } else if (x->use_wp) {
            if (distance_to(s, x->wp_x, x->wp_y) < 45.0f) x->use_wp = 0;
            else tx = x->wp_x, ty = x->wp_y;
        }
        const float d = distance_to(s, tx, ty);
        if (d <= (x->phase == PH_SEARCH ? SEARCH_ARRIVE : ARRIVE)) {
            if (x->phase == PH_MOVE && x->hover_unit >= 0 && point_ready(w, seat, x, hover)) return;
            if (x->phase == PH_MOVE) {
                if (++x->arrive_frames < ARRIVE_CHECK_FRAMES) return;
                if (retarget_to_touch(w, a, x, seat, hover)) return;
                Json j = {0};
                jadd(&j, "expected_unit", "%d", x->hover_unit);
                jadd(&j, "actual_unit", "%d", hover);
                jstr(&j, "aim_source", x->aim_source);
                emit(seat, "TARGET_REJECTED", &j, "at the aim point the native hover is %d, not %d; searching nearby", hover,
                     x->hover_unit);
                if (!x->search_count) build_ring_search(a, x, x->aim_x, x->aim_y);
                x->phase = PH_SEARCH;
                x->phase_frames = 0;
                Json started = {0};
                jadd(&started, "target_unit", "%d", x->target_unit);
                jadd(&started, "expected_unit", "%d", x->hover_unit);
                jadd(&started, "actual_unit", "%d", hover);
                jstr(&started, "aim_source", x->aim_source);
                jadd(&started, "budget_frames", "%d", search_budget(x->kind));
                jadd(&started, "search_points", "%d", x->search_count);
                emit(seat, "TARGET_SEARCH_STARTED", &started, NULL);
            } else {
                ++x->search_index;
                ++x->search_rounds;
            }
            return;
        }
        steer(a, s, tx, ty, !(x->use_wp && tx == x->wp_x && ty == x->wp_y), in);
        return;
    }
    case PH_SETTLE:
        if (x->kind != ACT_CANCEL_OR_DROP && !point_ready(w, seat, x, hover)) {
            x->phase = PH_MOVE;
            x->phase_frames = 0;
            return;
        }
        if (--x->settle > 0) return;
        x->phase = PH_PRESS;
        x->phase_frames = 0;
        /* fall through */
    case PH_PRESS: {
        in->button = 1;
        x->hold = 1;
        const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, x->pot);
        x->level_at_press = c ? c->level : -1;
        x->press_now = a->now;
        x->press_x = s->x, x->press_y = s->y;
        const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, seat);
        x->eat_bites = p ? p->bites : 0;
        if (x->kind == ACT_STIR) ++a->summary.stirs_attempted;
        if (x->kind == ACT_APPLY_SEASONING) ++a->summary.seasonings_attempted;
        Json j = {0};
        jadd(&j, "hold_frames", "%d", x->hold_target);
        jadd(&j, "hover_unit", "%d", hover);
        jadd(&j, "cursor", "[%.1f,%.1f]", s->x, s->y);
        emit(seat, "BUTTON_PRESS_REQUESTED", &j, "press on unit %d at (%.0f,%.0f), hold %d frames", hover, s->x, s->y,
             x->hold_target);
        x->phase = PH_HELD;
        x->phase_frames = 0;
        return;
    }
    case PH_HELD:
        if (s->press_latch && !x->latch_seen) {
            x->latch_seen = 1;
            Json j = {0};
            jadd(&j, "after_frames", "%d", x->hold);
            emit(seat, "BUTTON_PRESS_CONSUMED", &j, NULL);
        }
        /* The game acts on the release edge, on whatever its hover reports then: a hover that moved away during the hold
         * is waited out for a few frames instead of releasing onto another object. */
        if (x->hold < x->hold_target ||
            (x->kind != ACT_CANCEL_OR_DROP && !point_ready(w, seat, x, hover) && x->hold < x->hold_target + HOLD_EXTRA)) {
            in->button = 1;
            ++x->hold;
            return;
        }
        x->phase = PH_RELEASE;
        x->phase_frames = 0;
        /* fall through */
    case PH_RELEASE: {
        in->button = 0;
        Json j = {0};
        jadd(&j, "held_frames", "%d", x->hold);
        jadd(&j, "hover_unit", "%d", hover);
        jadd(&j, "hover_matches", "%d", point_ready(w, seat, x, hover));
        emit(seat, "BUTTON_RELEASE_REQUESTED", &j, NULL);
        x->phase = PH_CONFIRM;
        x->phase_frames = 0;
        return;
    }
    case PH_CONFIRM: {
        if (!x->release_seen && !s->press_latch && x->latch_seen) {
            x->release_seen = 1;
            Json j = {0};
            jadd(&j, "after_frames", "%d", x->phase_frames);
            emit(seat, "BUTTON_RELEASE_CONSUMED", &j, NULL);
        }
        const char *evidence = NULL;
        const Result r = check_result(w, seat, &evidence);
        if (r == RESULT_CONFIRMED) {
            action_confirmed(w, seat, evidence);
            return;
        }
        if (r == RESULT_REJECTED) {
            action_failed(w, seat, evidence, x->kind == ACT_PICK_INGREDIENT || x->kind == ACT_PICK_SEASONING);
            return;
        }
        if (x->phase_frames > action_timeout(x->kind))
            action_failed(w, seat, x->latch_seen ? "no native confirmation after the release" : "the press was never latched", 0);
        return;
    }
    default: return;
    }
}

static int resolve_slot(int seat, const AiCookFlowStep *step) {
    Agent *a = &agents[seat];
    if (step->slot == AI_COOK_SLOT_FIRST || step->slot == AI_COOK_SLOT_SECOND) return step->slot;
    if (a->bound_closest < 0 || !dish_active(&a->dish[a->bound_closest])) {
        int best = -1;
        for (int s = 0; s < SLOTS; ++s)
            if (dish_active(&a->dish[s]) && (best < 0 || dish_remaining(&a->dish[s]) < dish_remaining(&a->dish[best]))) best = s;
        a->bound_closest = best;
    }
    if (step->slot == AI_COOK_SLOT_CLOSEST) return a->bound_closest;
    for (int s = 0; s < SLOTS; ++s)
        if (s != a->bound_closest && dish_active(&a->dish[s])) return s;
    return -1;
}

static void step_event(int seat, const char *name, const char *detail) {
    Agent *a = &agents[seat];
    Json j = {0};
    const AiCookFlowStep *st = &a->profile->steps[a->pc];
    jadd(&j, "slot_param", "%d", st->slot);
    jadd(&j, "optional", "%d", (st->flags & AI_COOK_STEP_OPTIONAL) != 0);
    jstr(&j, "detail", detail);
    if (a->pc + 1 < a->profile->step_count) jstr(&j, "next_step", ai_cook_op_name(a->profile->steps[a->pc + 1].op));
    emit(seat, name, &j, strcmp(name, "FLOW_STEP_STARTED") ? "%s" : NULL, detail);
}

static void advance_step(int seat, const char *how) {
    Agent *a = &agents[seat];
    step_event(seat, "FLOW_STEP_COMPLETED", how);
    a->pc = (a->pc + 1) % a->profile->step_count;
    a->step_begun = 0;
    a->step_failures = 0;
}

static void skip_step(int seat, const char *why) {
    Agent *a = &agents[seat];
    step_event(seat, "FLOW_STEP_SKIPPED", why);
    a->pc = (a->pc + 1) % a->profile->step_count;
    a->step_begun = 0;
    a->step_failures = 0;
}

static int own_plate_eat_ready(const AiCookWorld *w, int seat) {
    const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, seat);
    if (!p || p->state != AI_COOK_PLATE_EAT_READY || p->bites <= 0) {
        agents[seat].plate_ready_since = -1;
        return 0;
    }
    if (agents[seat].plate_ready_since < 0) agents[seat].plate_ready_since = agents[seat].now;
    return agents[seat].now - agents[seat].plate_ready_since >= EAT_WAIT;
}

/* A dish on a stirrable level that has not taken its stir yet: its companion stays near the cookware. */
static int stir_pending(const Agent *a) {
    for (int s = 0; s < SLOTS; ++s) {
        const Dish *d = &a->dish[s];
        if (d->phase == DISH_COOKING && d->can_stir && d->level >= 1 && d->level <= 2 && !(d->stirred_levels >> d->level & 1)) return 1;
    }
    return 0;
}

static int plates_unknown(const AiCookWorld *w) {
    float x, y;
    for (int s = 0; s < AI_COOK_SEATS; ++s) {
        const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, s);
        if (p && seat_present(w, s) && !ai_cooking_learned_point(p->unit, AI_COOK_CARRY_DISH, &x, &y) &&
            !ai_cooking_learned_point(p->unit, AI_COOK_CARRY_NONE, &x, &y))
            return 1;
    }
    return 0;
}

/* While waiting on the game the cursor stays put; its only movement is passing along the plate row until every
 * present seat's plate has been reported by the native hover, so serving later aims at a verified point. */
static void wait_opportunity(const AiCookWorld *w, int seat, int pot, AiCookInput *in) {
    Agent *a = &agents[seat];
    const AiCookSeat *s = &w->seats[seat];
    (void)pot;
    a->surveying = 0;
    if (ai_cooking_seat_carry(w, seat, NULL) != AI_COOK_CARRY_NONE) return;
    if (own_plate_eat_ready(w, seat)) {
        const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, seat);
        start_action(w, seat, ACT_EAT, -1, p->unit, -1, seat, 0, "own plate is ready to eat");
        return;
    }
    if (!plates_unknown(w) || stir_pending(a)) return;
    Action route;
    memset(&route, 0, sizeof(route));
    build_row_search(w, seat & 1 ? 1 : -1, &route);
    if (!route.search_count) return;
    const int i = a->survey_index % route.search_count;
    if (distance_to(s, route.search_x[i], route.search_y[i]) <= SEARCH_ARRIVE) {
        ++a->survey_index;
        return;
    }
    a->surveying = 1;
    steer(a, s, route.search_x[i], route.search_y[i], 1, in);
}

static int fastest_new_dish(const AiCookWorld *w, const Agent *a) {
    int fastest = 1 << 30;
    for (int i = 0; i < w->object_count; ++i) {
        const AiCookObject *o = &w->objects[i];
        if (o->group == AI_COOK_FOOD && !ai_cooking_is_seasoning(o->item) && ingredient_free(o)) {
            const int f = new_dish_safe_frames(a, o->item);
            if (f < fastest) fastest = f;
        }
    }
    return fastest;
}

static int feasible_new_dish(const AiCookWorld *w, const Agent *a) {
    return fastest_new_dish(w, a) + a->profile->finish_margin <= w->frames_left;
}

static void time_rejection(const AiCookWorld *w, int seat) {
    Agent *a = &agents[seat];
    if (a->now - a->time_logged < TIME_LOG_FRAMES) return;
    a->time_logged = a->now;
    const int fastest = fastest_new_dish(w, a);
    Json j = {0};
    jadd(&j, "remaining_frames", "%d", w->frames_left);
    jadd(&j, "fastest_estimate_frames", "%d", fastest);
    jadd(&j, "finish_margin_frames", "%d", a->profile->finish_margin);
    jadd(&j, "shortfall_frames", "%d", fastest + a->profile->finish_margin - w->frames_left);
    emit(seat, "TIME_REJECTION", &j, "no new dish fits: fastest %d + margin %d frames, %d left", fastest, a->profile->finish_margin,
         w->frames_left);
}

static int dish_slot_of(const Agent *a, int food_unit) {
    for (int s = 0; s < SLOTS; ++s)
        if (food_unit >= 0 && a->dish[s].food_unit == food_unit) return s;
    return -1;
}

static int carried_too_long(const Agent *a) {
    return a->carry_since >= 0 && a->now - a->carry_since >= STUCK_CARRY_FRAMES && a->now >= a->drop_blocked_until;
}

/* A carried object the current step does not expect is put where it belongs before anything else; nothing is ever
 * left in the cursor while the flow restarts. */
static int resolve_carry(const AiCookWorld *w, int seat, int enabled) {
    Agent *a = &agents[seat];
    int unit = -1;
    const AiCookCarry carry = ai_cooking_seat_carry(w, seat, &unit);
    if (carry == AI_COOK_CARRY_NONE) {
        a->carry_since = -1;
        return 0;
    }
    if (a->carry_since < 0) a->carry_since = a->now;
    const AiCookFlowStep *st = &a->profile->steps[a->pc];
    const int slot = resolve_slot(seat, st);
    if (enabled && !carried_too_long(a)) {
        if (carry == AI_COOK_CARRY_FOOD && st->op == AI_COOK_OP_PLACE_INGREDIENT) return 0;
        if (carry == AI_COOK_CARRY_SEASONING && st->op == AI_COOK_OP_APPLY_SEASONING) return 0;
        if (carry == AI_COOK_CARRY_DISH && (st->op == AI_COOK_OP_SELECT_RECIPIENT || st->op == AI_COOK_OP_SERVE_DISH) &&
            slot >= 0 && a->dish[slot].food_unit == unit)
            return 0;
    }
    if (carry == AI_COOK_CARRY_DISH) {
        const int dish_slot = dish_slot_of(a, unit);
        const char *why = NULL;
        int plate = a->planned_recipient;
        if (plate < 0 || !plate_eligible(w, seat, plate, &why)) plate = choose_recipient(w, seat);
        if (plate >= 0 && !carried_too_long(a)) {
            a->planned_recipient = plate;
            const AiCookObject *p = ai_cooking_object_of(w, AI_COOK_PLATE, plate);
            start_action(w, seat, ACT_SERVE_DISH, dish_slot, p->unit, dish_slot >= 0 ? a->dish[dish_slot].pot : -1, plate, 0,
                         "carrying a dish outside the serving steps");
            return 1;
        }
        if (carried_too_long(a)) {
            start_action(w, seat, ACT_CANCEL_OR_DROP, dish_slot, unit, -1, -1, 0, "no plate for too long: returning the dish");
            return 1;
        }
        blocked(a, seat, "carrying a dish; no empty plate for an eligible participant");
        return 1;
    }
    if (carry == AI_COOK_CARRY_SEASONING) {
        for (int s = 0; s < SLOTS && enabled && !carried_too_long(a); ++s) {
            Dish *d = &a->dish[s];
            if (d->phase == DISH_COOKING && d->season_unit < 0 && ai_cooking_pot_state(w, d->pot) == AI_COOK_POT_IN_USE) {
                if (!seasoning_still_fits(w, seat, d, 0) && a->now >= a->drop_blocked_until) {
                    cancel_seasoning(w, seat, s);
                    return 1;
                }
                const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, d->pot);
                start_action(w, seat, ACT_APPLY_SEASONING, s, c->unit, d->pot, -1, 0, "holding a seasoning: applying it to own dish");
                return 1;
            }
        }
        Json j = {0};
        jadd(&j, "seasoning_unit", "%d", unit);
        jstr(&j, "reason", "no dish of this companion can take it: it is ready for removal, served or gone");
        emit(seat, "SEASONING_CANCELLED", &j, "carried seasoning %d put down: no dish left to season", unit);
        start_action(w, seat, ACT_CANCEL_OR_DROP, -1, unit, -1, -1, 0, "holding a seasoning with no own dish to season");
        return 1;
    }
    int use = slot >= 0 && !dish_active(&a->dish[slot]) ? slot : !dish_active(&a->dish[0]) ? 0 : !dish_active(&a->dish[1]) ? 1 : -1;
    int pot = use >= 0 ? a->reserved_pot[use] : -1;
    if (use >= 0 && (pot < 0 || ai_cooking_pot_state(w, pot) != AI_COOK_POT_AVAILABLE || pot_claimed_by_other(seat, pot) >= 0)) {
        const char *blocker = NULL;
        pot = choose_pot(w, seat, use, &blocker);
    }
    if (use >= 0 && pot >= 0 && !carried_too_long(a)) {
        a->reserved_pot[use] = pot;
        const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, pot);
        start_action(w, seat, ACT_PLACE_INGREDIENT, use, c->unit, pot, -1, 0, "holding an ingredient outside the placing step");
        return 1;
    }
    if (use < 0 || carried_too_long(a)) {
        start_action(w, seat, ACT_CANCEL_OR_DROP, -1, unit, -1, -1, 0, "no cookware for too long: putting the ingredient down");
        return 1;
    }
    blocked(a, seat, "holding an ingredient; no free cookware");
    return 1;
}

static void goto_step(Agent *a, AiCookOp op, int slot) {
    for (int i = 0; i < a->profile->step_count; ++i)
        if (a->profile->steps[i].op == op && (slot < 0 || a->profile->steps[i].slot == slot)) {
            a->pc = i;
            a->step_begun = 0;
            return;
        }
}

static void replan_cycle(int seat, const char *why) {
    Agent *a = &agents[seat];
    Json j = {0};
    jadd(&j, "failures", "%d", a->step_failures);
    jstr(&j, "reason", why);
    emit(seat, "REPLAN", &j, "step %s: %s; replanning the cycle from the native state", step_name(a), why);
    a->step_failures = 0;
    for (int s = 0; s < SLOTS; ++s) {
        a->planned_unit[s] = -1;
        a->plan[s].valid = 0;
        if (!dish_active(&a->dish[s])) a->reserved_pot[s] = -1;
    }
    a->planned_recipient = -1;
    a->pc = 0;
    a->step_begun = 0;
    if (active_dishes(a)) goto_step(a, AI_COOK_OP_MONITOR_COOKING, -1);
}

#define SKIP(why)               \
    do {                        \
        skip_step(seat, (why)); \
        return;                 \
    } while (0)
#define DONE(how)                  \
    do {                           \
        advance_step(seat, (how)); \
        return;                    \
    } while (0)

static void step_reserve(const AiCookWorld *w, int seat, const AiCookFlowStep *st, int slot, AiCookInput *in) {
    Agent *a = &agents[seat];
    const int optional = (st->flags & AI_COOK_STEP_OPTIONAL) != 0;
    const char *blocker = NULL;
    if (slot < 0) SKIP("no slot");
    if (dish_active(&a->dish[slot])) DONE("the slot already has a dish");
    if (a->plan[slot].valid && a->reserved_pot[slot] >= 0 && !pot_unusable(w, seat, a->reserved_pot[slot], slot))
        DONE("reservation still valid");
    if (slot == 1 && (st->flags & AI_COOK_STEP_IF_SAFE)) {
        if (late(a)) SKIP("second dish: the camp is late");
        if (!second_cookware_ok(w, seat)) SKIP("second dish: it would leave no cookware for the others");
    }
    if (!feasible_new_dish(w, a)) {
        if (optional) SKIP("no dish can finish before the timer");
        time_rejection(w, seat);
        blocked(a, seat, "no new dish can finish before the timer; finishing existing work");
        wait_opportunity(w, seat, a->last_pot, in);
        return;
    }
    if (!plan_recipe(w, seat, slot, -1, &blocker)) {
        if (optional) SKIP(blocker);
        blocked(a, seat, blocker);
        wait_opportunity(w, seat, a->last_pot, in);
        return;
    }
    DONE("recipe and cookware planned");
}

static void step_select_ingredient(const AiCookWorld *w, int seat, const AiCookFlowStep *st, int slot, AiCookInput *in) {
    Agent *a = &agents[seat];
    const char *blocker = NULL;
    if (slot < 0) SKIP("no slot");
    if (dish_active(&a->dish[slot])) DONE("the slot already has a dish");
    if (ai_cooking_seat_carry(w, seat, NULL) == AI_COOK_CARRY_FOOD) DONE("already holding an ingredient");
    if (slot == 1 && a->reserved_pot[1] < 0) SKIP("no cookware reserved for the second dish");
    if (!plan_still_valid(w, seat, slot, 0)) {
        const int fixed = a->reserved_pot[slot] >= 0 && !pot_unusable(w, seat, a->reserved_pot[slot], slot) ? a->reserved_pot[slot] : -1;
        if (!plan_recipe(w, seat, slot, fixed, &blocker)) {
            if (st->flags & AI_COOK_STEP_OPTIONAL) SKIP(blocker);
            blocked(a, seat, blocker);
            wait_opportunity(w, seat, a->last_pot, in);
            return;
        }
    }
    const RecipePlan *plan = &a->plan[slot];
    const int estimate = new_dish_frames(a, plan->item);
    Json j = {0};
    jadd(&j, "slot", "%d", slot);
    jadd(&j, "unit", "%d", plan->unit);
    jadd(&j, "item", "%d", plan->item);
    jadd(&j, "estimated_frames", "%d", estimate);
    jadd(&j, "margin_frames", "%d", w->frames_left - estimate);
    jadd(&j, "value", "%d", value_of(plan->item));
    emit(seat, "TARGET_SELECTED", &j, "ingredient unit %d (item %d), about %d frames to serve, margin %d", plan->unit, plan->item,
         estimate, w->frames_left - estimate);
    DONE("ingredient selected");
}

static void step_pick_ingredient(const AiCookWorld *w, int seat, const AiCookFlowStep *st, int slot, AiCookInput *in) {
    Agent *a = &agents[seat];
    const char *blocker = NULL;
    if (slot < 0) SKIP("no slot");
    if (dish_active(&a->dish[slot])) DONE("the slot already has a dish");
    if (ai_cooking_seat_carry(w, seat, NULL) == AI_COOK_CARRY_FOOD) DONE("already holding an ingredient");
    const AiCookObject *o = ai_cooking_object_by_unit(w, a->planned_unit[slot]);
    if (!o || ingredient_unusable(w, seat, o) || !a->plan[slot].valid) {
        if ((st->flags & AI_COOK_STEP_OPTIONAL) && a->planned_unit[slot] < 0) SKIP("no ingredient selected for this slot");
        if (a->planned_unit[slot] >= 0) {
            Json j = {0};
            jadd(&j, "unit", "%d", a->planned_unit[slot]);
            jstr(&j, "reason", o ? "no longer free" : "gone: picked, placed or respawned");
            emit(seat, "TARGET_REJECTED", &j, "planned ingredient %d is %s; choosing again", a->planned_unit[slot],
                 o ? "no longer free" : "gone");
        }
        a->plan[slot].valid = 0;
        const int fixed = a->reserved_pot[slot] >= 0 && !pot_unusable(w, seat, a->reserved_pot[slot], slot) ? a->reserved_pot[slot] : -1;
        if (!plan_recipe(w, seat, slot, fixed, &blocker)) {
            if (st->flags & AI_COOK_STEP_OPTIONAL) SKIP(blocker);
            blocked(a, seat, blocker);
            wait_opportunity(w, seat, a->last_pot, in);
            return;
        }
        o = ai_cooking_object_by_unit(w, a->planned_unit[slot]);
        if (!o) return;
    }
    start_action(w, seat, ACT_PICK_INGREDIENT, slot, o->unit, a->reserved_pot[slot], -1, 1, "flow step");
}

static void step_place_ingredient(const AiCookWorld *w, int seat, const AiCookFlowStep *st, int slot) {
    Agent *a = &agents[seat];
    const char *blocker = NULL;
    if (slot < 0) SKIP("no slot");
    if (dish_active(&a->dish[slot])) DONE("the slot already has a dish");
    if (ai_cooking_seat_carry(w, seat, NULL) != AI_COOK_CARRY_FOOD) {
        if (st->flags & AI_COOK_STEP_OPTIONAL) SKIP("not holding an ingredient");
        goto_step(a, AI_COOK_OP_PICK_INGREDIENT, slot);
        return;
    }
    int pot = a->reserved_pot[slot];
    const AiCookObject *reserved = pot >= 0 ? ai_cooking_object_of(w, AI_COOK_COOKWARE, pot) : NULL;
    if (!reserved || pot_unusable(w, seat, pot, slot)) {
        const int old = pot;
        if (!plan_recipe(w, seat, slot, -1, &blocker)) {
            blocked(a, seat, blocker);
            return;
        }
        pot = a->reserved_pot[slot];
        Json j = {0};
        jadd(&j, "previous_pot", "%d", old);
        jadd(&j, "pot", "%d", pot);
        emit(seat, "REPLAN", &j, "reserved cookware %d unavailable; placing into cookware %d while holding the food", old, pot);
        a->reserved_pot[slot] = pot;
    }
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, pot);
    start_action(w, seat, ACT_PLACE_INGREDIENT, slot, c->unit, pot, -1, 1, "flow step");
}

static void step_pick_seasoning(const AiCookWorld *w, int seat, const AiCookFlowStep *st, int slot, AiCookInput *in) {
    Agent *a = &agents[seat];
    const char *blocker = NULL;
    (void)st;
    Dish *d = slot >= 0 ? &a->dish[slot] : NULL;
    if (!d || d->phase != DISH_COOKING) SKIP("no cooking dish in this slot");
    if (ai_cooking_seat_carry(w, seat, NULL) == AI_COOK_CARRY_SEASONING) DONE("already holding a seasoning");
    if (d->season_unit >= 0) {
        blocked(a, seat, "waiting for the game to accept the previous seasoning");
        wait_opportunity(w, seat, d->pot, in);
        return;
    }
    if (d->seasonings >= d->seasonings_wanted) SKIP("seasoning plan complete");
    if (!seasoning_candidate(w, seat, d)) SKIP("the optional seasoning does not fit in the time left");
    const AiCookObject *o = choose_seasoning(w, seat, d, &blocker);
    if (!o) {
        d->season_block_until = a->now + BACKOFF_FRAMES;
        SKIP("no unused seasoning available");
    }
    const int need = season_cycle_frames(w, seat, d, o);
    if (!season_time_ok(w, a, d, need)) {
        if (d->level >= AI_COOK_BEST_LEVEL) skip_seasoning_for_quality(w, seat, d, need);
        d->season_block_until = a->now + BACKOFF_FRAMES;
        SKIP("the chosen seasoning does not fit before the dish overcooks");
    }
    a->planned_unit[slot] = o->unit;
    char why[64];
    snprintf(why, sizeof(why), "seasoning %d of %d (%s)", d->seasonings + 1, d->seasonings_wanted, ai_cook_seasoning_name(o->item));
    start_action(w, seat, ACT_PICK_SEASONING, slot, o->unit, d->pot, -1, 1, why);
}

static void step_apply_seasoning(const AiCookWorld *w, int seat, int slot) {
    Agent *a = &agents[seat];
    Dish *d = slot >= 0 ? &a->dish[slot] : NULL;
    if (ai_cooking_seat_carry(w, seat, NULL) != AI_COOK_CARRY_SEASONING) {
        if (d && d->season_unit >= 0) DONE("seasoning released; acceptance is tracked on the dish");
        SKIP("not holding a seasoning");
    }
    if (!d || d->phase != DISH_COOKING || ai_cooking_pot_state(w, d->pot) != AI_COOK_POT_IN_USE)
        SKIP("the dish can no longer take seasoning");
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, d->pot);
    start_action(w, seat, ACT_APPLY_SEASONING, slot, c->unit, d->pot, -1, 1, "flow step");
}

static void step_monitor_or_stir(const AiCookWorld *w, int seat, const AiCookFlowStep *st, int slot, AiCookInput *in) {
    Agent *a = &agents[seat];
    const int stir_step = st->op == AI_COOK_OP_STIR;
    Dish *d = slot >= 0 ? &a->dish[slot] : NULL;
    if (!d || !dish_active(d)) SKIP("no dish in this slot");
    if (d->phase >= DISH_READY_FOR_REMOVAL) {
        if (stir_step) SKIP("the dish became ready before a stir was possible");
        DONE("dish ready for removal");
    }
    if ((stir_step || (st->flags & AI_COOK_STEP_STIRS)) && stir_allowed(w, d) && !backed_off(a, ACT_STIR, d->pot)) {
        const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, d->pot);
        char why[64];
        snprintf(why, sizeof(why), "cookware %d at level %d allows a stir", d->pot, c->level);
        start_action(w, seat, ACT_STIR, slot, c->unit, d->pot, -1, stir_step, why);
        return;
    }
    if (!stir_step && ai_cooking_seat_carry(w, seat, NULL) == AI_COOK_CARRY_NONE && seasoning_candidate(w, seat, d)) {
        goto_step(a, AI_COOK_OP_PICK_SEASONING, slot);
        return;
    }
    if (stir_step && (st->flags & AI_COOK_STEP_OPTIONAL)) SKIP("no stir available right now");
    char why[96];
    snprintf(why, sizeof(why), "dish in cookware %d cooking at level %d", d->pot, d->level);
    blocked(a, seat, why);
    wait_opportunity(w, seat, d->pot, in);
}

static void step_remove(const AiCookWorld *w, int seat, int slot, AiCookInput *in) {
    Agent *a = &agents[seat];
    Dish *d = slot >= 0 ? &a->dish[slot] : NULL;
    if (!d || !dish_active(d)) SKIP("no dish in this slot");
    int unit = -1;
    if (ai_cooking_seat_carry(w, seat, &unit) == AI_COOK_CARRY_DISH && unit == d->food_unit) DONE("the dish is already carried");
    const AiCookObject *c = ai_cooking_object_of(w, AI_COOK_COOKWARE, d->pot);
    if (backed_off(a, ACT_REMOVE_DISH, d->pot)) {
        blocked(a, seat, "removal paused after repeated failures on this cookware");
        wait_opportunity(w, seat, d->pot, in);
        return;
    }
    if (!removal_allowed(w, d)) {
        if (stir_allowed(w, d) && stirs_in_flow(a) && !backed_off(a, ACT_STIR, d->pot)) {
            start_action(w, seat, ACT_STIR, slot, c->unit, d->pot, -1, 0, "stir while waiting to remove");
            return;
        }
        blocked(a, seat, "waiting for the cookware to allow removal");
        wait_opportunity(w, seat, d->pot, in);
        return;
    }
    set_dish_phase(seat, slot, DISH_REMOVAL_REQUESTED, "removal planned");
    start_action(w, seat, ACT_REMOVE_DISH, slot, c->unit, d->pot, -1, 1, "flow step");
}

static void step_select_recipient(const AiCookWorld *w, int seat, const AiCookFlowStep *st, int slot, AiCookInput *in) {
    Agent *a = &agents[seat];
    Dish *d = slot >= 0 ? &a->dish[slot] : NULL;
    const AiCookCarry carry = ai_cooking_seat_carry(w, seat, NULL);
    if ((st->flags & AI_COOK_STEP_OPTIONAL) && (!d || !dish_active(d))) SKIP("no dish in this slot");
    const int plate = choose_recipient(w, seat);
    if (plate < 0) {
        if ((st->flags & AI_COOK_STEP_OPTIONAL) && carry != AI_COOK_CARRY_DISH) SKIP("no empty plate");
        if (carry == AI_COOK_CARRY_DISH && carried_too_long(a)) {
            int unit = -1;
            ai_cooking_seat_carry(w, seat, &unit);
            start_action(w, seat, ACT_CANCEL_OR_DROP, slot, unit, -1, -1, 0, "no plate for too long: returning the dish");
            return;
        }
        blocked(a, seat, "no empty plate for an eligible participant");
        if (carry == AI_COOK_CARRY_NONE) wait_opportunity(w, seat, d ? d->pot : -1, in);
        return;
    }
    a->planned_recipient = plate;
    if (d) d->recipient = plate;
    Json j = {0};
    jadd(&j, "recipient_seat", "%d", plate);
    jstr(&j, "recipient_kind", w->seats[plate].kind == AI_COOK_SEAT_HUMAN ? "human" : "CPU");
    jadd(&j, "plate_fills", "%d", plate_fills[plate]);
    emit(seat, "TARGET_SELECTED", &j, "recipient seat %d (%s, %d dishes received so far)", plate,
         w->seats[plate].kind == AI_COOK_SEAT_HUMAN ? "player" : "companion", plate_fills[plate]);
    DONE("recipient selected");
}

static void step_serve(const AiCookWorld *w, int seat, const AiCookFlowStep *st, int slot) {
    Agent *a = &agents[seat];
    Dish *d = slot >= 0 ? &a->dish[slot] : NULL;
    int unit = -1;
    if (ai_cooking_seat_carry(w, seat, &unit) != AI_COOK_CARRY_DISH) {
        if ((st->flags & AI_COOK_STEP_OPTIONAL) || !d || !dish_active(d)) SKIP("not carrying a dish");
        goto_step(a, AI_COOK_OP_REMOVE_DISH, st->slot);
        return;
    }
    const char *why = NULL;
    const int reevaluate = a->profile->serve == AI_COOK_SERVE_LEAST_FED && a->planned_recipient >= 0;
    if (a->planned_recipient < 0 || !plate_eligible(w, seat, a->planned_recipient, &why) || reevaluate) {
        const int old = a->planned_recipient;
        const int plate = choose_recipient(w, seat);
        if (reevaluate && (plate < 0 || plate == old) && plate_eligible(w, seat, old, &why)) {
            a->planned_recipient = old;
            why = NULL;
            goto serve;
        }
        if (reevaluate && plate >= 0) why = "the party was re-evaluated before serving";
        if (plate < 0) {
            if (carried_too_long(a)) {
                start_action(w, seat, ACT_CANCEL_OR_DROP, slot, unit, -1, -1, 0, "no plate for too long: returning the dish");
                return;
            }
            blocked(a, seat, "carrying a dish; no empty plate for an eligible participant");
            return;
        }
        Json j = {0};
        jadd(&j, "previous_recipient", "%d", old);
        jadd(&j, "recipient_seat", "%d", plate);
        jstr(&j, "reason", why ? why : "none chosen");
        emit(seat, "REPLAN", &j, "recipient %d replaced (%s); serving seat %d instead", old, why ? why : "none chosen", plate);
        a->planned_recipient = plate;
    }
serve:;
    const int dish_slot = dish_slot_of(a, unit) >= 0 ? dish_slot_of(a, unit) : slot;
    const AiCookObject *plate = ai_cooking_object_of(w, AI_COOK_PLATE, a->planned_recipient);
    if (backed_off(a, ACT_SERVE_DISH, 100 + a->planned_recipient)) {
        a->planned_recipient = -1;
        blocked(a, seat, "serving this plate paused after repeated failures; choosing again");
        return;
    }
    if (dish_slot >= 0) set_dish_phase(seat, dish_slot, DISH_SERVING_REQUESTED, "serving planned");
    start_action(w, seat, ACT_SERVE_DISH, dish_slot, plate->unit, dish_slot >= 0 ? a->dish[dish_slot].pot : -1,
                 a->planned_recipient, 1, "flow step");
}

static void step_repeat(const AiCookWorld *w, int seat) {
    Agent *a = &agents[seat];
    if (active_dishes(a) && ai_cooking_seat_carry(w, seat, NULL) == AI_COOK_CARRY_NONE) {
        a->bound_closest = -1;
        goto_step(a, AI_COOK_OP_MONITOR_COOKING, -1);
        return;
    }
    ++a->summary.cycles_completed;
    Json j = {0};
    jadd(&j, "cycles_completed", "%u", a->summary.cycles_completed);
    jadd(&j, "frames_left", "%d", w->frames_left);
    emit(seat, "FLOW_CYCLE_COMPLETED", &j, "cycle %u completed", a->summary.cycles_completed);
    a->pc = 0;
    a->step_begun = 0;
    a->bound_closest = -1;
    if (feasible_new_dish(w, a)) {
        ++a->summary.cycles_started;
        Json k = {0};
        jadd(&k, "cycle", "%u", a->summary.cycles_started);
        emit(seat, "FLOW_STARTED", &k, "cycle %u started", a->summary.cycles_started);
    } else {
        blocked(a, seat, "no new dish can finish before the timer; the flow waits");
    }
    think_wait(a, late(a));
}

static void release_gourmet(int seat, const char *how, int item, int unit) {
    if (gourmet_released) return;
    gourmet_released = 1;
    const Agent *g = &agents[seat];
    Json j = {0};
    jadd(&j, "gourmet_seat", "%d", seat);
    jadd(&j, "frames_before_first_recipe", "%d", g->now);
    jstr(&j, "released_by", how);
    jadd(&j, "item", "%d", item);
    jadd(&j, "ingredient_unit", "%d", unit);
    jstr(&j, "scope", "initial reservations only; no ingredient stays reserved afterwards");
    emit(seat, "GOURMET_INITIAL_PRIORITY", &j, "other companions may choose now (%s after %d frames)", how, g->now);
}

/* The Gourmet Cook evaluates and reserves its first recipe before the other companions make theirs; the hold ends as soon
 * as it has chosen, found nothing, or waited GOURMET_FIRST_FRAMES. */
static int gourmet_holds(const AiCookWorld *w, int seat) {
    if (gourmet_seat < 0 || gourmet_released || seat == gourmet_seat || agents[seat].first_planned) return 0;
    const Agent *g = &agents[gourmet_seat];
    if (g->first_planned || w->seats[gourmet_seat].kind != AI_COOK_SEAT_AI) {
        release_gourmet(gourmet_seat, "first recipe reserved", -1, -1);
        return 0;
    }
    if (g->now >= GOURMET_FIRST_FRAMES) {
        release_gourmet(gourmet_seat, "timeout", -1, -1);
        return 0;
    }
    return 1;
}

static void run_step(const AiCookWorld *w, int seat, AiCookInput *in) {
    Agent *a = &agents[seat];
    const AiCookFlowStep *st = &a->profile->steps[a->pc];
    const int slot = resolve_slot(seat, st);
    if (!a->step_begun) {
        a->step_begun = 1;
        step_event(seat, "FLOW_STEP_STARTED", ai_cook_op_name(st->op));
    }
    if ((st->op == AI_COOK_OP_RESERVE_COOKWARE || st->op == AI_COOK_OP_SELECT_INGREDIENT) && gourmet_holds(w, seat)) {
        blocked(a, seat, "waiting for the Gourmet Cook's first recipe");
        return;
    }
    if (a->step_failures >= STEP_FAILURES) {
        if (st->flags & AI_COOK_STEP_OPTIONAL) SKIP("bounded retries used up");
        replan_cycle(seat, "bounded retries used up");
        return;
    }
    switch (st->op) {
    case AI_COOK_OP_RESERVE_COOKWARE: step_reserve(w, seat, st, slot, in); return;
    case AI_COOK_OP_SELECT_INGREDIENT: step_select_ingredient(w, seat, st, slot, in); return;
    case AI_COOK_OP_PICK_INGREDIENT: step_pick_ingredient(w, seat, st, slot, in); return;
    case AI_COOK_OP_PLACE_INGREDIENT: step_place_ingredient(w, seat, st, slot); return;
    case AI_COOK_OP_PICK_SEASONING: step_pick_seasoning(w, seat, st, slot, in); return;
    case AI_COOK_OP_APPLY_SEASONING: step_apply_seasoning(w, seat, slot); return;
    case AI_COOK_OP_MONITOR_COOKING:
    case AI_COOK_OP_STIR: step_monitor_or_stir(w, seat, st, slot, in); return;
    case AI_COOK_OP_REMOVE_DISH: step_remove(w, seat, slot, in); return;
    case AI_COOK_OP_SELECT_RECIPIENT: step_select_recipient(w, seat, st, slot, in); return;
    case AI_COOK_OP_SERVE_DISH: step_serve(w, seat, st, slot); return;
    case AI_COOK_OP_REPEAT: step_repeat(w, seat); return;
    default: return;
    }
}

#undef SKIP
#undef DONE

enum { IDLE_REACTION, IDLE_COOKING, IDLE_TIMER, IDLE_BACKOFF, IDLE_RESOURCE, IDLE_OTHER };
static const char *const kIdleNames[IDLE_KINDS] = {"reaction", "cooking_wait", "timer", "backoff", "resource", "other"};

static int idle_kind(const Agent *a) {
    if (a->wait > 0) return IDLE_REACTION;
    if (a->now < a->backoff_until) return IDLE_BACKOFF;
    if (!a->blocker) return active_dishes(a) ? IDLE_COOKING : IDLE_OTHER;
    if (strstr(a->blocker, "timer")) return IDLE_TIMER;
    if (strstr(a->blocker, "cooking") || strstr(a->blocker, "waiting") || strstr(a->blocker, "stir")) return IDLE_COOKING;
    if (strstr(a->blocker, "paused")) return IDLE_BACKOFF;
    return IDLE_RESOURCE;
}

static void watch_progress(const AiCookWorld *w, int seat) {
    Agent *a = &agents[seat];
    int waiting_on_game = 0;
    for (int s = 0; s < SLOTS; ++s) waiting_on_game |= a->dish[s].phase == DISH_COOKING;
    if (waiting_on_game && a->act.kind == ACT_NONE) a->progress_frame = a->now;
    if (a->now - a->progress_frame < BLOCKER_FRAMES || a->now - a->blocker_frame < BLOCKER_FRAMES) return;
    a->blocker_frame = a->now;
    Json j = {0};
    jadd(&j, "seconds_without_confirmation", "%d", (a->now - a->progress_frame) / FPS);
    jstr(&j, "blocker", a->blocker ? a->blocker : a->act.kind ? kActNames[a->act.kind] : "none");
    jadd(&j, "tutorial_active", "%d", w->tutorial_active);
    emit(seat, "REPLAN", &j, "no confirmed action for %d s (blocker: %s); replanning from the native state",
         (a->now - a->progress_frame) / FPS, a->blocker ? a->blocker : "none");
    for (int s = 0; s < SLOTS; ++s) {
        a->planned_unit[s] = -1;
        a->plan[s].valid = 0;
        if (!dish_active(&a->dish[s])) a->reserved_pot[s] = -1;
    }
    a->step_failures = 0;
    a->progress_frame = a->now;
    if (a->act.kind != ACT_NONE && a->act.phase <= PH_SETTLE) finish_action(a);
}

static void print_flow(int seat) {
    const Agent *a = &agents[seat];
    char line[700];
    size_t used = 0;
    for (int i = 0; i < a->profile->step_count && used < sizeof(line) - 48; ++i) {
        const AiCookFlowStep *st = &a->profile->steps[i];
        static const char *const slots[] = {"", "#2", "#closest", "#remaining"};
        used += (size_t)snprintf(line + used, sizeof(line) - used, "%s%s%s%s%s", i ? " > " : "",
                                 st->flags & AI_COOK_STEP_OPTIONAL ? "[" : "", ai_cook_op_name(st->op), slots[st->slot],
                                 st->flags & AI_COOK_STEP_OPTIONAL ? "]" : "");
    }
    Json j = {0};
    jadd(&j, "seed", "\"0x%08x\"", camp_seed);
    jadd(&j, "preferred_pot", "%d", a->preferred_pot);
    jstr(&j, "sequence", line);
    jadd(&j, "class", "\"%s\"", class_name(cur->seats[seat].klass));
    emit(seat, "FLOW_ASSIGNED", &j, "preferred cookware %d | %s", a->preferred_pot, line);
}

void ai_cooking_begin(const AiCookCamp *camp, const AiCookWorld *world) {
    memset(agents, 0, sizeof(agents));
    driven = 0;
    served_any = 0;
    corr_next = 0;
    cur = world;
    camp_frames = world->frames_left > 0 ? world->frames_left : 1;
    camp_session = camp->session;
    camp_seed = camp->seed;
    cache_begin(world, camp->camp);
    memset(human_idle_frames, 0, sizeof(human_idle_frames));
    memset(camp_item_count, 0, sizeof(camp_item_count));
    memset(estimated_bonus, 0, sizeof(estimated_bonus));
    memset(observed_bonus, 0, sizeof(observed_bonus));
    memset(missing_logged, 0, sizeof(missing_logged));
    for (int i = 0; i < AI_COOK_SEATS; ++i) plate_cook[i] = -1, plate_observed[i] = 0;
    memset(plate_bites, 0, sizeof(plate_bites));
    memset(plate_item, 0, sizeof(plate_item));
    memset(plate_variant, 0, sizeof(plate_variant));
    memset(plate_quality, 0, sizeof(plate_quality));
    memset(human_last_x, 0, sizeof(human_last_x));
    memset(human_last_y, 0, sizeof(human_last_y));
    memset(removed_at_level, 0, sizeof(removed_at_level));
    stir_opportunities = stir_hits = 0;
    camp_search_frames = camp_wasted_frames = camp_inaccessible = serve_busy_replans = 0;
    gourmet_seat = -1;
    gourmet_released = 0;
    removal_level = AI_COOK_BEST_LEVEL;
    level3_failures = level3_confirmed = 0;
    for (int i = 0; i < AI_COOK_SEATS; ++i) agents[i].second_logged = agents[i].time_logged = -SECOND_LOG_FRAMES;
    for (int i = 0; i < AI_COOK_SEATS; ++i) {
        plate_fills[i] = plate_eaten[i] = 0;
        plate_linked[i] = -1;
        plate_state_name[i][0] = 0;
    }
    for (int pot = 0; pot < AI_COOK_POTS; ++pot) pot_watch_unit[pot] = -1;
    unsigned eligible = 0;
    int count = 0;
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        if (world->seats[seat].kind != AI_COOK_SEAT_AI) continue;
        eligible |= 1u << seat;
        ++count;
    }
    int8_t profiles[AI_COOK_SEATS];
    ai_cook_assign(camp->seed, eligible, camp->forget_previous ? NULL : previous_profile, profiles);
    if (test_profiles_set)
        for (int seat = 0; seat < AI_COOK_SEATS; ++seat) profiles[seat] = (eligible >> seat & 1u) ? test_profiles[seat] : -1;
    int pots[AI_COOK_POTS] = {0, 1, 2, 3};
    uint32_t pot_rng = ai_cook_stream(camp->seed, 0x907);
    for (int i = AI_COOK_POTS - 1; i > 0; --i) {
        pot_rng ^= pot_rng << 13;
        pot_rng ^= pot_rng >> 17;
        pot_rng ^= pot_rng << 5;
        const int j = (int)(pot_rng % (uint32_t)(i + 1)), t = pots[i];
        pots[i] = pots[j];
        pots[j] = t;
    }
    printf(LOG "[00:00] SESSION %u camp %s build %s | timer %d frames (%.1f s) | seed 0x%08x (%s) | companions %d\n",
           camp->session, camp->camp ? camp->camp : "-", camp->build ? camp->build : "?", world->frames_left,
           world->frames_left / (double)FPS, camp->seed, camp->seed_overridden ? "from DCP_DEBUG_SAULO_AI_COOKING_SEED" : "random",
           count);
    int pot = 0;
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        Agent *a = &agents[seat];
        a->summary.profile = -1;
        a->preferred_pot = a->last_pot = a->last_recipient = a->planned_recipient = a->bound_closest = -1;
        a->carry_since = a->plate_ready_since = -1;
        a->last_item = -1;
        a->last_fault_unit = -1;
        for (int s = 0; s < SLOTS; ++s) {
            release_slot(a, s);
            a->reserved_pot[s] = a->planned_unit[s] = -1;
        }
        a->sign_x = a->sign_y = 1.0f;
        if (profiles[seat] < 0) continue;
        a->profile_id = profiles[seat];
        a->profile = ai_cook_profile(profiles[seat]);
        a->summary.profile = a->profile_id;
        a->rng = ai_cook_stream(camp->seed, (uint32_t)seat + 1u);
        a->preferred_pot = pots[pot++ % AI_COOK_POTS];
        a->wait = random_between(a, 10, 45);
        if (a->profile_id == AI_COOK_GOURMET_PROFILE) {
            a->wait = random_between(a, 1, 6);
            gourmet_seat = seat;
        }
        a->summary.cycles_started = 1;
        previous_profile[seat] = (int8_t)a->profile_id;
        print_flow(seat);
        Json j = {0};
        jadd(&j, "cycle", "%u", 1u);
        emit(seat, "FLOW_STARTED", &j, NULL);
        if (a->profile_id == AI_COOK_GOURMET_PROFILE) {
            Json g = {0};
            jadd(&g, "companions", "%d", count);
            jadd(&g, "seed", "\"0x%08x\"", camp->seed);
            jadd(&g, "camp_variant", "%d", world->camp);
            emit(seat, "GOURMET_ASSIGNED", &g, "Gourmet Cook assigned (%d companions, seed 0x%08x)", count, camp->seed);
        }
    }
    if (event_sink) {
        char fields[900];
        snprintf(fields, sizeof(fields),
                 "\"session\":%u,\"reset\":[\"agents, flows, reservations, plans, dishes\",\"target fault histories\",\"action correlation\","
                 "\"plate meal history, bite counters, pending bonus observations\",\"completed dishes and recipe statistics\","
                 "\"stir statistics and completion estimates\",\"removal level and level-3 evidence\",\"held-object tracking\","
                 "\"Gourmet first-recipe hold\",\"human idle tracking\"],"
                 "\"retained\":[\"native cursor positions (the game keeps its cursors where the last camp left them)\","
                 "\"plate and cookware hover points keyed by seat and cookware index, only for the same camp and seats\","
                 "\"previous camp's profiles, used to rotate the Gourmet Cook\"],"
                 "\"hover_points_kept\":%d,\"initial_plate_bites\":[%d,%d,%d,%d]",
                 camp->session, hover_entries, plate_bites[0], plate_bites[1], plate_bites[2], plate_bites[3]);
        event_sink(-1, "SESSION_STATE_RESET", fields);
    }
}

void ai_cooking_set_profiles_for_tests(const int8_t profiles[AI_COOK_SEATS]) {
    test_profiles_set = profiles != NULL;
    if (profiles) memcpy(test_profiles, profiles, sizeof(test_profiles));
}

void ai_cooking_end(void) {
    driven = 0;
}

unsigned ai_cooking_driven_mask(void) {
    return driven;
}

int ai_cooking_served_any(void) {
    return served_any;
}

const AiCookSeatSummary *ai_cooking_summary(int seat) {
    return seat >= 0 && seat < AI_COOK_SEATS ? &agents[seat].summary : NULL;
}

int ai_cooking_seat_status(int seat, AiCookSeatStatus *out) {
    if (seat < 0 || seat >= AI_COOK_SEATS || !out || !agents[seat].profile) return 0;
    const Agent *a = &agents[seat];
    out->profile = a->profile_id + 1;
    out->step = step_name(a);
    out->action = a->act.kind == ACT_NONE && a->surveying ? "SURVEY_PLATES" : kActNames[a->act.kind];
    out->phase = kPhaseNames[a->act.phase];
    out->expected_unit = a->act.kind ? a->act.hover_unit : -1;
    out->corr = a->act.corr;
    return 1;
}

void ai_cooking_describe(const AiCookWorld *w, int seat, char *text, size_t size) {
    if (!text || !size) return;
    if (seat < 0 || seat >= AI_COOK_SEATS || !agents[seat].profile) {
        snprintf(text, size, "no profile");
        return;
    }
    const Agent *a = &agents[seat];
    int unit = -1;
    const AiCookCarry carry = w ? ai_cooking_seat_carry(w, seat, &unit) : AI_COOK_CARRY_NONE;
    snprintf(text, size, "flow %d %s | step %s | %s/%s target %d | carry %s %d | dishes %s@%d %s@%d | %s",
             a->profile_id + 1, a->profile->name, step_name(a), kActNames[a->act.kind], kPhaseNames[a->act.phase],
             a->act.target_unit, kCarryNames[carry], unit, kDishNames[a->dish[0].phase], a->dish[0].pot,
             kDishNames[a->dish[1].phase], a->dish[1].pot, a->blocker ? a->blocker : "-");
}

void ai_cooking_frame(const AiCookWorld *world, int enabled, AiCookInput out[AI_COOK_SEATS]) {
    memset(out, 0, sizeof(AiCookInput) * AI_COOK_SEATS);
    unsigned mask = 0;
    cur = world;
    ai_cooking_learn_hover(world);
    watch_plates(world);
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        const AiCookSeat *h = &world->seats[seat];
        if (h->kind != AI_COOK_SEAT_HUMAN) continue;
        const int moved = hypotf(h->x - human_last_x[seat], h->y - human_last_y[seat]) > 1.0f || h->held;
        human_idle_frames[seat] = moved ? 0 : human_idle_frames[seat] + 1;
        human_last_x[seat] = h->x, human_last_y[seat] = h->y;
    }
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        Agent *a = &agents[seat];
        const AiCookSeat *s = &world->seats[seat];
        if (!a->profile || s->kind != AI_COOK_SEAT_AI || !s->has_cursor) continue;
        if (!world->playing) {
            if (a->act.kind != ACT_NONE && a->act.phase <= PH_SETTLE) finish_action(a);
            continue;
        }
        ++a->now;
        refresh_faults(world, a);
        a->vel = a->moved_once ? hypotf(s->x - a->pos_x, s->y - a->pos_y) : 0.0f;
        a->pos_x = s->x, a->pos_y = s->y, a->moved_once = 1;
        for (int slot = 0; slot < SLOTS; ++slot) sync_dish(world, seat, slot);
        const AiCookCarry carry = ai_cooking_seat_carry(world, seat, NULL);
        if (!enabled && carry == AI_COOK_CARRY_NONE && (a->act.kind == ACT_NONE || a->act.phase <= PH_SETTLE)) {
            finish_action(a);
            continue;
        }
        mask |= 1u << seat;
        if (a->act.kind != ACT_NONE) {
            run_action(world, seat, &out[seat]);
        } else if (a->wait > 0) {
            --a->wait;
        } else if (!resolve_carry(world, seat, enabled) && enabled) {
            a->blocker = NULL;
            run_step(world, seat, &out[seat]);
        }
        if (a->act.kind == ACT_NONE && carry == AI_COOK_CARRY_NONE) {
            ++a->idle_by[idle_kind(a)];
            if (!active_dishes(a)) ++a->summary.idle_frames;
        }
        if (enabled) watch_progress(world, seat);
    }
    watch_pots(world);
    driven = mask;
}

static const char *final_state(const AiCookWorld *w, int seat) {
    const Agent *a = &agents[seat];
    switch (ai_cooking_seat_carry(w, seat, NULL)) {
    case AI_COOK_CARRY_FOOD: return "holding an ingredient";
    case AI_COOK_CARRY_SEASONING: return "holding a seasoning";
    case AI_COOK_CARRY_DISH: return "carrying a cooked dish";
    default: break;
    }
    if (active_dishes(a)) return "dish still in cookware";
    return a->act.kind ? "mid-action" : "idle";
}

static void recipes_report(Json *j, int seat, const Agent *a) {
    const RecipeStats *r = &a->recipes;
    char seasonings[160], missing[240], history[300];
    size_t n = 0, m = 0, h = 0;
    seasonings[0] = missing[0] = history[0] = 0;
    for (int k = 0; k < AI_COOK_SEASONING_TYPES; ++k)
        n += (size_t)snprintf(seasonings + n, sizeof(seasonings) - n, "%s\"%s\":%u", k ? "," : "",
                              ai_cook_seasoning_name(AI_COOK_FIRST_SEASONING + k), r->seasonings_accepted_by_type[k]);
    for (int i = 0; i < AI_COOK_INGREDIENT_COUNT && m < sizeof(missing) - 40; ++i)
        if (r->missing_special[i])
            m += (size_t)snprintf(missing + m, sizeof(missing) - m, "%s\"%s\"", m ? "," : "", ai_cook_ingredient(AI_COOK_FIRST_INGREDIENT + i)->name);
    const unsigned shown = r->history_count < 6 ? r->history_count : 6;
    for (unsigned i = 0; i < shown; ++i)
        h += (size_t)snprintf(history + h, sizeof(history) - h, "%s\"%s\"", i ? "," : "",
                              r->history[(r->history_count - shown + i) % 6]);
    Json o = {0};
    jstr(&o, "profile", a->profile ? a->profile->name : "-");
    jadd(&o, "selected", "%u", r->selected);
    jadd(&o, "prepared", "%u", r->prepared);
    jadd(&o, "completed", "%u", r->completed);
    jadd(&o, "replanned", "%u", r->replanned);
    jadd(&o, "failed", "%u", r->failed);
    jadd(&o, "fallbacks", "%u", r->fallbacks);
    jadd(&o, "common_ingredients", "%u", r->common_used);
    jadd(&o, "special_ingredients", "%u", r->special_used);
    jadd(&o, "frying_pan", "%u", r->cookware_used[0]);
    jadd(&o, "cooking_pot", "%u", r->cookware_used[1]);
    jadd(&o, "seasonings_accepted", "{%s}", seasonings);
    jadd(&o, "intended_recipient_kept", "%u", r->intended_matched);
    jadd(&o, "prep_seconds", "%.1f", r->prep_frames / (double)FPS);
    jbonus(&o, "estimated_bonus_percent", r->estimated, 1);
    jbonus(&o, "observed_bonus_percent", r->observed, 1);
    jstr(&o, "bonus_note", "estimated = expected from the game's formula when served; observed = the formula applied to the quality the game stored once the third bite was seen");
    jadd(&o, "recent_recipes", "[%s]", history);
    if (a->profile_id == AI_COOK_GOURMET_PROFILE) {
        jadd(&o, "top_ranked_selected", "%u", r->top_available);
        jadd(&o, "top_ranked_completed", "%u", r->top_completed);
        jadd(&o, "missing_rare_ingredients", "[%s]", missing);
        jstr(&o, "seasoning_strategy", "up to three distinct seasonings, best multiplier first, lifted at level 3");
    }
    jadd(j, "recipes", "{%s}", o.text);
    printf(LOG "seat %d recipes: selected %u prepared %u completed %u failed %u fallbacks %u | common %u special %u | pan %u pot %u | estimated bonus %d/%d/%d/%d%% observed %d/%d/%d/%d%% | prep %.0fs\n",
           seat, r->selected, r->prepared, r->completed, r->failed, r->fallbacks, r->common_used, r->special_used, r->cookware_used[0],
           r->cookware_used[1], r->estimated[0], r->estimated[1], r->estimated[2], r->estimated[3], r->observed[0], r->observed[1],
           r->observed[2], r->observed[3], r->prep_frames / (double)FPS);
    if (a->profile_id == AI_COOK_GOURMET_PROFILE)
        printf(LOG "seat %d Gourmet Cook: top-ranked recipe completed %u of %u times | missing rare ingredients: %s | seasonings: %s\n", seat,
               r->top_completed, r->top_available, m ? missing : "none", seasonings);
}

void ai_cooking_print_summary(const AiCookWorld *w) {
    unsigned served = 0, failed = 0, confirmed = 0, companions = 0, recovered = 0, cycles = 0;
    cur = w;
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        Agent *a = &agents[seat];
        AiCookSeatSummary *s = &a->summary;
        if (!a->profile) continue;
        ++companions;
        served += s->served;
        failed += s->failures;
        confirmed += s->confirmed;
        recovered += s->recoveries_ok;
        cycles += s->cycles_completed;
        char unfinished[240];
        size_t n = 0;
        unfinished[0] = 0;
        for (int slot = 0; slot < SLOTS; ++slot) {
            const Dish *d = &a->dish[slot];
            if (!dish_active(d)) continue;
            n += (size_t)snprintf(unfinished + n, sizeof(unfinished) - n, "%sdish %d (item %d) in cookware %d %s at level %d, %d frames to go",
                                  n ? "; " : "", d->food_unit, d->item, d->pot, kDishNames[d->phase], d->level, dish_remaining(d));
        }
        if (!n) snprintf(unfinished, sizeof(unfinished), "%s", a->blocker ? a->blocker : "none");
        Json j = {0};
        jadd(&j, "class", "\"%s\"", class_name(w->seats[seat].klass));
        jadd(&j, "participant", "\"0x%llx\"", (unsigned long long)w->seats[seat].participant);
        jadd(&j, "cycles_started", "%u", s->cycles_started);
        jadd(&j, "cycles_completed", "%u", s->cycles_completed);
        jadd(&j, "picked", "%u", s->picked);
        jadd(&j, "placed", "%u", s->placed);
        jadd(&j, "seasonings_attempted", "%u", s->seasonings_attempted);
        jadd(&j, "seasonings_accepted", "%u", s->seasonings_accepted);
        jadd(&j, "stirs_attempted", "%u", s->stirs_attempted);
        jadd(&j, "stirs_accepted", "%u", s->stirs_accepted);
        jadd(&j, "removed", "%u", s->removed);
        jadd(&j, "served", "%u", s->served);
        jadd(&j, "recipients", "[%u,%u,%u,%u]", s->served_to[0], s->served_to[1], s->served_to[2], s->served_to[3]);
        jadd(&j, "eat_clicks", "%u", s->eat_clicks);
        jadd(&j, "own_plate_fills", "%d", plate_fills[seat]);
        jadd(&j, "targeting", "{\"search_frames\":%d,\"wasted_frames\":%d,\"inaccessible_marks\":%d}", a->search_frames, a->wasted_frames,
             a->inaccessible_marks);
        jadd(&j, "removed_at_level", "[%u,%u,%u,%u,%u]", a->removed_at_level[0], a->removed_at_level[1], a->removed_at_level[2],
             a->removed_at_level[3], a->removed_at_level[4]);
        jadd(&j, "requested", "%u", s->requested);
        jadd(&j, "confirmed", "%u", s->confirmed);
        jadd(&j, "failed", "%u", s->failures);
        jadd(&j, "recoveries", "%u", s->recoveries);
        jadd(&j, "idle_seconds", "%.1f", s->idle_frames / (double)FPS);
        jstr(&j, "final_action", a->final_action);
        jstr(&j, "final_state", final_state(w, seat));
        jstr(&j, "unfinished", unfinished);
        recipes_report(&j, seat, a);
        {
            char idle[200];
            size_t used = 0;
            for (int k = 0; k < IDLE_KINDS; ++k)
                used += (size_t)snprintf(idle + used, sizeof(idle) - used, "%s\"%s\":%.1f", k ? "," : "", kIdleNames[k], a->idle_by[k] / (double)FPS);
            jadd(&j, "idle_by_reason_seconds", "{%s}", idle);
            printf(LOG "seat %d idle seconds by reason: %s\n", seat, idle);
        }
        jadd(&j, "serve_frames", "{\"count\":%u,\"mean\":%.0f,\"max\":%u}", s->served,
             s->served ? (double)s->serve_frames / s->served : 0.0, s->serve_frames_max);
        jadd(&j, "cache", "{\"hit\":%u,\"cross_context\":%u,\"miss\":%u}", s->cache_hits, s->cache_cross, s->cache_misses);
        jadd(&j, "native_dispatch",
             "{\"handler_entered\":%u,\"handler_rejected\":%u,\"stir_commands\":%u,\"stir_accepted\":%u,\"remove_commands\":%u,"
             "\"remove_accepted\":%u,\"serve_commands\":%u,\"eat_commands\":%u,\"deferred\":%u}",
             s->handler_entered, s->handler_rejected, s->stir_commands, s->stir_dispatched, s->remove_commands, s->remove_dispatched,
             s->serve_commands, s->eat_commands, s->deferred);
        printf(LOG "seat %d native dispatch: handler entered %u, predicted rejected %u; dispatched: stir click %u (accepted %u), remove "
                   "click %u (accepted %u), serve %u, eat %u; confirmed by state: stirs %u, removals %u, serves %u; deferred %u\n",
               seat, s->handler_entered, s->handler_rejected, s->stir_commands, s->stir_dispatched, s->remove_commands,
               s->remove_dispatched, s->serve_commands, s->eat_commands, s->stirs_accepted, s->removed, s->served, s->deferred);
        emit(seat, "SEAT_REPORT", &j,
             "report: cycles %u/%u | picked %u placed %u | seasoning %u/%u | stirs %u/%u | removed %u served %u (to seats %u/%u/%u/%u) "
             "| eat clicks %u, own plate filled %d times | requested %u confirmed %u failed %u recoveries %u | idle %.1fs | "
             "final %s, %s | unfinished: %s",
             s->cycles_completed, s->cycles_started, s->picked, s->placed, s->seasonings_accepted, s->seasonings_attempted,
             s->stirs_accepted, s->stirs_attempted, s->removed, s->served, s->served_to[0], s->served_to[1], s->served_to[2],
             s->served_to[3], s->eat_clicks, plate_fills[seat], s->requested, s->confirmed, s->failures, s->recoveries,
             s->idle_frames / (double)FPS, a->final_action[0] ? a->final_action : "none", final_state(w, seat), unfinished);
    }
    printf(LOG "camp %u report: companions %u, cycles completed %u, meals served by companions %u, confirmed actions %u, failed "
               "actions %u, successful recoveries %u, meals received per seat %d/%d/%d/%d, bites eaten per seat %d/%d/%d/%d (the game's "
               "score is separate)\n",
           camp_session, companions, cycles, served, confirmed, failed, recovered, plate_fills[0], plate_fills[1], plate_fills[2],
           plate_fills[3], plate_eaten[0], plate_eaten[1], plate_eaten[2], plate_eaten[3]);
    printf(LOG "camp %u targeting: %d search frames (%d wasted on failed targets), %d objects marked inaccessible, %d busy-plate replans | "
               "dishes lifted at level 1/2/3/4: %u/%u/%u/%u | stirs taken %d of %d windows\n",
           camp_session, camp_search_frames, camp_wasted_frames, camp_inaccessible, serve_busy_replans, removed_at_level[1], removed_at_level[2],
           removed_at_level[3], removed_at_level[4], stir_hits, stir_opportunities);
    if (event_sink) {
        char fields[1500];
        int gourmet = -1;
        for (int seat = 0; seat < AI_COOK_SEATS; ++seat)
            if (agents[seat].profile && agents[seat].profile_id == AI_COOK_GOURMET_PROFILE) gourmet = seat;
        size_t at = (size_t)snprintf(fields, sizeof(fields),
                 "\"companions\":%u,\"cycles_completed\":%u,\"served\":%u,\"confirmed\":%u,\"failed\":%u,\"recoveries_ok\":%u,\"plate_fills\":[%d,%d,%d,%d],\"bites_eaten\":[%d,%d,%d,%d],"
                 "\"seed\":\"0x%08x\",\"gourmet_seat\":%d,\"camp_variant\":%d,\"removal_level\":%d",
                 companions, cycles, served, confirmed, failed, recovered, plate_fills[0], plate_fills[1], plate_fills[2], plate_fills[3],
                 plate_eaten[0], plate_eaten[1], plate_eaten[2], plate_eaten[3], camp_seed, gourmet, w->camp, removal_level);
        at += (size_t)snprintf(fields + at, sizeof(fields) - at,
                               ",\"search_frames\":%d,\"wasted_targeting_frames\":%d,\"targets_marked_inaccessible\":%d,\"plate_busy_replans\":%d,"
                               "\"stir_opportunities\":%d,\"stir_hits\":%d,\"removed_at_level\":[%u,%u,%u,%u,%u],\"level3_confirmed\":%d",
                               camp_search_frames, camp_wasted_frames, camp_inaccessible, serve_busy_replans, stir_opportunities, stir_hits,
                               removed_at_level[0], removed_at_level[1], removed_at_level[2], removed_at_level[3], removed_at_level[4],
                               level3_confirmed);
        at += (size_t)snprintf(fields + at, sizeof(fields) - at, ",\"estimated_bonus_percent_by_seat\":[");
        for (int seat = 0; seat < AI_COOK_SEATS && at < sizeof(fields) - 80; ++seat)
            at += (size_t)snprintf(fields + at, sizeof(fields) - at, "%s[%d,%d,%d,%d]", seat ? "," : "", estimated_bonus[seat][0],
                                   estimated_bonus[seat][1], estimated_bonus[seat][2], estimated_bonus[seat][3]);
        at += (size_t)snprintf(fields + at, sizeof(fields) - at, "],\"observed_bonus_percent_by_seat\":[");
        for (int seat = 0; seat < AI_COOK_SEATS && at < sizeof(fields) - 80; ++seat)
            at += (size_t)snprintf(fields + at, sizeof(fields) - at, "%s[%d,%d,%d,%d]", seat ? "," : "", observed_bonus[seat][0],
                                   observed_bonus[seat][1], observed_bonus[seat][2], observed_bonus[seat][3]);
        snprintf(fields + at, sizeof(fields) - at, "]");
        event_sink(-1, "CAMP_REPORT", fields);
    }
}
