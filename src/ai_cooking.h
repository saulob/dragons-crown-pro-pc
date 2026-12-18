/* AI Companion Cooking: AI-controlled companions cook at the camp through their own native cursor, driven by
 * per-seat virtual input; the game performs every pickup, stir, removal, serving, eating and score. The logic here works
 * on a snapshot of the camp and returns the stick and confirm button of each AI seat; ai_cooking_hooks.c reads and drives
 * the game. */
#ifndef DCP_AI_COOKING_H
#define DCP_AI_COOKING_H

#include <stddef.h>
#include <stdint.h>

#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { AI_COOK_SEATS = 4, AI_COOK_POTS = 4, AI_COOK_MAX_OBJECTS = 64 };

/* Camp object groups by native subtype: 0-3 station (stir and remove), 4-7 dish carrier, 8-11 cookware, 12+seat
 * plate, 16+ ingredient or seasoning. */
typedef enum { AI_COOK_STATION, AI_COOK_CARRIER, AI_COOK_COOKWARE, AI_COOK_PLATE, AI_COOK_FOOD } AiCookGroup;

/* Native object state byte (+0x103) values seen in the US 1.00 camp; their meaning depends on the group. */
enum {
    AI_COOK_IDLE = 0xa4,
    AI_COOK_FOOD_HELD = 0,
    AI_COOK_FOOD_RELEASED = 2,
    AI_COOK_FOOD_IN_COOKWARE = 3,
    AI_COOK_FOOD_HOVERED = 9,
    AI_COOK_FOOD_UNHOVERED = 10,
    AI_COOK_FOOD_APPEARING = 11,
    AI_COOK_FOOD_SPAWNING = 128,
    AI_COOK_POT_HIGHLIGHTED = 0,
    AI_COOK_POT_UNHIGHLIGHTED = 1,
    AI_COOK_POT_PLACED = 2,
    AI_COOK_POT_COOKING = 3,
    AI_COOK_POT_STIRRING = 4,
    AI_COOK_POT_LIFTED = 5,
    AI_COOK_POT_SERVED = 6,
    AI_COOK_STATION_HOVERED = 12,
    AI_COOK_STATION_PRESSED = 14,
    AI_COOK_CARRIER_RETURNED = 1,
    AI_COOK_CARRIER_CARRIED = 5,
    AI_COOK_CARRIER_SERVED = 6,
    AI_COOK_PLATE_HOVERED = 0,   /* a cursor is over the empty plate */
    AI_COOK_PLATE_UNHOVERED = 1, /* the cursor left; the plate stays here, empty and free, until it is served */
    AI_COOK_PLATE_FILLED = 5,
    AI_COOK_PLATE_SERVED_DONE = 6,
    AI_COOK_PLATE_EAT_READY = 7,
    AI_COOK_PLATE_EATING = 8,
    AI_COOK_LEVEL_DONE = 4,
    AI_COOK_FIRST_SEASONING = 113,
    AI_COOK_LAST_SEASONING = 117
};

typedef struct {
    uint64_t address; /* valid this frame only; identity is the native unit id */
    int unit;         /* native unit id, -1 when it could not be read */
    AiCookGroup group;
    int index; /* pot 0..3 for stations, carriers and cookware; seat for a plate; table record for food */
    int subtype, item, state, step;
    float x, y, z, hit_x, hit_y, hit_z;
    float touch_x, touch_y; /* the native touch test's point: (x + hit_x, y + hit_y + z + hit_z) */
    int positioned;         /* the touch point is not the spawn origin */
    int linked;             /* station/carrier/cookware/plate: the unit it holds (+0x38c0), -1 */
    int target;             /* food: the unit it was released toward (+0x3bb8), -1 */
    int level;              /* cookware: -1 empty, 0..4 */
    int placer;             /* cookware: the seat that put the food in, -1 */
    int bites;              /* plate: bites left, -1 elsewhere */
    float quality;          /* food */
    /* Station: the stir and remove controls (min x, min y, max x, max y) in the cursor's space, as the station's click
     * handler tests the click point; valid when the game has set them. */
    float control[2][4];
    int controls_valid;
} AiCookObject;

enum { AI_COOK_CONTROL_STIR, AI_COOK_CONTROL_REMOVE };

typedef enum { AI_COOK_SEAT_EMPTY, AI_COOK_SEAT_HUMAN, AI_COOK_SEAT_AI, AI_COOK_SEAT_REMOTE } AiCookSeatKind;

typedef struct {
    AiCookSeatKind kind;
    int has_cursor, active;
    int klass;
    uint64_t participant; /* the native seat record */
    float x, y;           /* the cursor point the native touch test uses (+0x3f0) */
    int hover_unit;       /* the camp manager's hovered unit of the seat, -1 */
    uint64_t held;        /* address of the object the cursor carries (held interface, carried state); 0 */
    int press_latch;      /* the cursor's native confirm latch */
} AiCookSeat;

typedef struct {
    AiCookSeat seats[AI_COOK_SEATS];
    AiCookObject objects[AI_COOK_MAX_OBJECTS];
    int object_count;
    uint32_t frame;  /* camp manager frames since the camp opened */
    int frames_left; /* the camp timer, in frames */
    uint64_t timer;  /* the camp's timer object, 0 when unread */
    int time_frozen; /* Stop Cooking Timer is holding this camp's countdown: remaining time limits nothing */
    int camp;        /* 0..2 for camp A..C, -1 when unread */
    int playing;     /* the cooking phase runs and the timer is not paused */
    const char *gate; /* why `playing` is 0; NULL while it is 1 */
    int tutorial_step, tutorial_active;
    int score_total;
} AiCookWorld;

typedef struct {
    float stick_x, stick_y; /* -1..1 */
    int button;             /* the camp confirm (native action 0x2a) held this frame */
} AiCookInput;

typedef struct {
    uint32_t seed;
    int forget_previous; /* assign profiles without avoiding the previous camp's */
    unsigned session;
    const char *camp; /* optional camp name for the log */
    const char *build;
} AiCookCamp;

typedef struct {
    int profile; /* 0..5, -1 when the seat is not a companion */
    unsigned cycles_started, cycles_completed;
    unsigned picked, placed, seasonings_attempted, seasonings_accepted, stirs_attempted, stirs_accepted;
    unsigned removed, served, eaten_bites, eat_clicks;
    unsigned served_to[AI_COOK_SEATS];
    unsigned requested, confirmed, failures, recoveries, recoveries_ok;
    unsigned idle_frames;
    unsigned handler_entered, handler_rejected;
    unsigned serve_frames, serve_frames_max, deferred, cache_hits, cache_cross, cache_misses;
} AiCookSeatSummary;

/* What a companion does right now, for the per-frame input capture. */
typedef struct {
    int profile;
    const char *step;   /* the flow step */
    const char *action; /* the native action in progress */
    const char *phase;  /* the input phase of that action */
    int expected_unit;  /* the unit the native hover must report, -1 */
    unsigned corr;
} AiCookSeatStatus;

/* The game's food record of an item: cooking time per level in frames, the score value, the bonus blocks the two cookware
 * kinds produce (HP, ATK, DEF, SCORE in hundredths of a percent) and the quality multiplier of each seasoning. */
typedef struct {
    int level_frames[3];
    int total_frames;
    int value;
    int special; /* the record's flag at +0x18; its meaning is not established */
    int bonus[2][4];
    float seasoning[5];
} AiCookFood;
void ai_cooking_set_food_table(const AiCookFood *foods, int first_item, int count);

/* One camp: call begin when it opens, frame once per simulation frame, end when it closes. */
void ai_cooking_begin(const AiCookCamp *camp, const AiCookWorld *world);
/* `enabled` may change at any time; while off, a seat that still carries something puts it down, then stops. */
void ai_cooking_frame(const AiCookWorld *world, int enabled, AiCookInput out[AI_COOK_SEATS]);
void ai_cooking_end(void);
/* The seats the AI drives this frame: their native cursor takes virtual input. */
unsigned ai_cooking_driven_mask(void);
int ai_cooking_served_any(void);
const AiCookSeatSummary *ai_cooking_summary(int seat);
int ai_cooking_seat_status(int seat, AiCookSeatStatus *out);
void ai_cooking_describe(const AiCookWorld *world, int seat, char *text, size_t size);
/* Prints each companion's and the camp's completion report. */
void ai_cooking_print_summary(const AiCookWorld *world);

/* Native semantics shared by the executor, the capture and the tests. */
typedef enum {
    AI_COOK_POT_AVAILABLE,
    AI_COOK_POT_IN_USE,          /* food cooking, levels 0..3 */
    AI_COOK_POT_READY,           /* level 4: removal allowed */
    AI_COOK_POT_DISH_OUT,        /* the dish was lifted and is carried */
    AI_COOK_POT_CLEANUP_PENDING, /* served; the cookware still holds its link or level */
    AI_COOK_POT_UNKNOWN
} AiCookPotState;
AiCookPotState ai_cooking_pot_state(const AiCookWorld *world, int pot);
const char *ai_cooking_pot_state_name(AiCookPotState state);
typedef enum { AI_COOK_CARRY_NONE, AI_COOK_CARRY_FOOD, AI_COOK_CARRY_SEASONING, AI_COOK_CARRY_DISH } AiCookCarry;
/* What the seat's cursor carries, from its held interface and the object's carried state; `unit` is the food. */
AiCookCarry ai_cooking_seat_carry(const AiCookWorld *world, int seat, int *unit);
const AiCookObject *ai_cooking_object_by_unit(const AiCookWorld *world, int unit);
const AiCookObject *ai_cooking_object_of(const AiCookWorld *world, AiCookGroup group, int index);
int ai_cooking_is_seasoning(int item);
/* Remembers where each seat's native hover reported a unit; the executor aims at those verified points. */
void ai_cooking_learn_hover(const AiCookWorld *world);
int ai_cooking_learned_point(int unit, AiCookCarry context, float *x, float *y);
void ai_cooking_forget_hover(void);

/* A click the game dispatched to a station or plate handler, with the branch the handler takes ("STIR", "REMOVE",
 * "SERVE", "EAT") or why it returns without a command. */
void ai_cooking_native_click(int seat, AiCookGroup group, int index, const char *branch, int accepted, float x, float y);

/* Receives every telemetry event: `fields` is ready JSON without braces. */
void ai_cooking_set_event_sink(void (*sink)(int seat, const char *event, const char *fields));

/* The setting. */
void ai_cooking_set_enabled(int enabled);
int ai_cooking_enabled(void);

enum {
    AI_COOK_SITE_MANAGER_FRAME,
    AI_COOK_SITE_GET_PAD,
    AI_COOK_SITE_PAD_AXIS,
    AI_COOK_SITE_CURSOR_GATE,
    AI_COOK_SITE_TOUCH_GATE,
    AI_COOK_SITE_HUMAN_TOUCH_A,
    AI_COOK_SITE_HUMAN_TOUCH_B,
    AI_COOK_SITE_HUMAN_TOUCH_C,
    AI_COOK_SITE_HUMAN_CONFIRM,
    AI_COOK_SITE_CONFIRM_PAD,
    AI_COOK_SITE_STATION_CLICK,
    AI_COOK_SITE_PLATE_CLICK,
    AI_COOK_SITE_COUNT
};

/* The camp hook sites and the food table a build's image holds. */
typedef struct {
    uint32_t sites[AI_COOK_SITE_COUNT];
    uint8_t originals[AI_COOK_SITE_COUNT][GUEST_HOOK_MAX_LENGTH]; /* the bytes each hook replaces, as located */
    uint32_t food_table;
} AiCookSites;

/* The game side (ai_cooking_hooks.c). Locate reads the unpatched image: every site once, the callees and witnesses, the
 * camp code against the verified code and the food table; NULL when all hold, else why not. */
const char *ai_cooking_locate(const uint8_t *image, uint64_t size, const char *game, AiCookSites *sites);
/* 1 for a build whose executable was read (its sites are pinned), 0 for a supported build that is searched. */
int ai_cooking_build_known(const char *game);
size_t ai_cooking_stub_bytes(const char *game);
/* `sites` NULL: not located, `failure` says why. */
int ai_cooking_install(uint8_t *image, uint64_t size, uint64_t entry, const char *game, int online, const AiCookSites *sites,
                       const char *failure, uint8_t *stubs, size_t stubs_size);
int ai_cooking_available(void);
/* Called once per camp when an AI companion first served a dish: its buffs and score count as assistance. */
void ai_cooking_set_assist_observer(void (*observer)(void));
/* Every readable camp manager frame, AI setting on or off: the camp's timer object, its frames, the cooking phase and a
 * seated remote player (Stop Cooking Timer, src/cooking_timer.h). */
void ai_cooking_set_camp_observer(void (*observer)(uint64_t timer, int frames_left, int cooking, int remote));
/* Asked once per camp frame, after the camp observer, whether the countdown of `timer` is being held. */
void ai_cooking_set_time_frozen_query(int (*query)(uint64_t timer));
/* For the tests: the profiles the next camp assigns instead of the random assignment (NULL restores it). */
void ai_cooking_set_profiles_for_tests(const int8_t profiles[AI_COOK_SEATS]);
/* For the tests: selects a build without patching anything and runs one site's handler on host memory. */
int ai_cooking_select_build_for_tests(const char *game);
void ai_cooking_run_handler_for_tests(int site, GuestRegs *regs);
int ai_cooking_read_camp_for_tests(uint64_t manager, AiCookWorld *world);
int ai_cooking_camp_time_frozen_for_tests(void);
/* The raw button the virtual pad uses for the camp confirm, -1 before a pad was built. */
int ai_cooking_confirm_button_for_tests(void);
/* The game's food table: where it is (0 unless found exactly once), and its cooking times and values. */
uint64_t ai_cooking_find_food_table(const uint8_t *image, uint64_t size);
int ai_cooking_read_food_table(const uint8_t *image, uint64_t size, uint64_t table, AiCookFood *foods, int capacity,
                               int *first_item);

#ifdef __cplusplus
}
#endif

#endif
