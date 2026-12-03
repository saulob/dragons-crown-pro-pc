/* DEBUG_SAULO: temporary development entry to the original Cooking Camp (CUSA10454 1.00, offline only). Active only
 * while DCP_DEBUG_SAULO_COOKING_CAMP is 1; removed or replaced before AI Cooking is committed. */
#ifndef DCP_DEBUG_COOKING_CAMP_H
#define DCP_DEBUG_COOKING_CAMP_H

#include <stddef.h>
#include <stdint.h>

#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DEBUG_COOKING_CAMP_ENV "DCP_DEBUG_SAULO_COOKING_CAMP"
#define DEBUG_COOKING_BOSS_ENV "DCP_DEBUG_SAULO_COOKING_BOSS"
/* 1 keeps the game's camp tutorial; otherwise the game's own "tutorial seen" flag is set inside the session's snapshot. */
#define DEBUG_COOKING_TUTORIAL_ENV "DCP_DEBUG_SAULO_COOKING_TUTORIAL"
#define DEBUG_COOKING_COMPANIONS 3
#define DEBUG_COOKING_CAMPS 3
#define DEBUG_COOKING_BOSS_ROUNDS 9

/* Ctrl+F4, Ctrl+F5 and Ctrl+F6 start camps A, B and C: bare F4 quits a Boss Battle fight. Ctrl+F3 starts camp A
 * alone for the reference capture: bare F3 is the Ping display of Online Play. SDL3 scancodes. */
#define DEBUG_COOKING_FIRST_SCANCODE 61
#define DEBUG_COOKING_SOLO_SCANCODE 60
#define DEBUG_COOKING_SOLO 3
#define DEBUG_COOKING_MOD_CTRL 1
#define DEBUG_COOKING_MOD_OTHER 2

int debug_cooking_camp_enabled(const char *value);
/* The camp a hotkey starts, 0..2, DEBUG_COOKING_SOLO for the solo camp A; -1 for any other key or modifier. */
int debug_cooking_camp_hotkey(int scancode, int modifiers);
/* Which boss route the rounds that have two ingredient routes use: 1 by default, 2, or 0 for none. */
int debug_cooking_boss_route(const char *value);
/* The dungeon rounds (bit 0..8) whose boss ingredient is offered: all unless the value is "none" (no boss ingredients) or
 * "only:0,5,7" (just those rounds). The rest of the camp's ingredients are the game's own. */
unsigned debug_cooking_boss_rounds(const char *value);
/* The route value written for a dungeon round (0..8) so its boss ingredient is offered; 0 for none. */
int debug_cooking_boss_value(int round, int route);

typedef struct {
    int32_t id;
    int class_index;
    int level;
} DebugCookingAdventurer;

/* Up to `want` pool indices of different classes, different from the lead's where the pool allows, then repeated
 * classes to fill the party. */
int debug_cooking_camp_pick(const DebugCookingAdventurer *pool, int count, int lead_class, int *picked, int want);
int debug_cooking_camp_distinct(const DebugCookingAdventurer *pool, int count, int lead_class);

typedef struct {
    const char *name;
    uint32_t offset;
    uint8_t length;
    uint8_t original[GUEST_HOOK_MAX_LENGTH];
} DebugCookingSite;
size_t debug_cooking_camp_sites(const DebugCookingSite **sites);
const GuestHookHandler *debug_cooking_camp_handlers(void);
/* The camp message type: the signed word at +0x10; -1 for no message. */
int debug_cooking_camp_message_type(uint64_t message);
int debug_cooking_camp_verify(const uint8_t *image, uint64_t size);

typedef void(GUEST_HOOK_ABI *DebugCookingRequestFn)(uint64_t server, const char *round, int stage, int entry,
                                                    const char *stage_name, const uint8_t *route, int force, int code,
                                                    int slot, int option, const void *places);
typedef void(GUEST_HOOK_ABI *DebugCookingInnPartyFn)(uint64_t inn);
typedef uint8_t *(GUEST_HOOK_ABI *DebugCookingPlayDataFn)(uint64_t save);
typedef int(GUEST_HOOK_ABI *DebugCookingGenerateFn)(uint8_t *list, uint64_t game, int tier, int level, int flag);
typedef uint8_t(GUEST_HOOK_ABI *DebugCookingTierFn)(uint64_t save);
typedef void(GUEST_HOOK_ABI *DebugCookingPlanFn)(uint8_t *plan, int index, int value);

typedef struct {
    DebugCookingRequestFn request;
    DebugCookingInnPartyFn inn_party;
    DebugCookingPlayDataFn play_data;
    DebugCookingGenerateFn generate;
    DebugCookingTierFn tier;
    DebugCookingPlanFn plan_id, plan_ai;
} DebugCookingFunctions;

/* Replaces the game functions and arms the hotkeys; the install uses it with the image's own. */
void debug_cooking_camp_arm(const DebugCookingFunctions *functions);

/* Zero when the variable is not 1 or the build is not supported. */
size_t debug_cooking_camp_stub_bytes(const char *game);
int debug_cooking_camp_install(uint8_t *image, uint64_t size, uint64_t entry, const char *game, int online,
                               uint8_t *stubs, size_t stubs_size);

/* Window thread: 1 when the key is a debug hotkey the module took. */
int debug_cooking_camp_key(int scancode, int repeat, int modifiers, int input_owned);

typedef struct {
    uint64_t inn, context, scene, server;
    int local_seats, remote_seats;
    int online_room; /* a Boss Battle Online room or visit is selected */
    int busy;        /* a Boss Battle page or transition owns the Inn */
} DebugCookingInn;

/* Every frame of the Inn menu: 1 when a camp was requested this frame and the menu must do nothing else. */
int debug_cooking_camp_inn_frame(const DebugCookingInn *inn);
void debug_cooking_camp_inn_arrived(void);
void debug_cooking_camp_title_reached(void);
/* The stage-end act's request for Hydeland while a camp runs: 1 when it must go to the Inn. */
int debug_cooking_camp_town_return(void);
int debug_cooking_camp_active(void);
/* The camp, 0..2, the debug entry is in; -1 otherwise. */
int debug_cooking_camp_variant(void);
/* 1 while the session is the Ctrl+F3 solo reference capture. */
int debug_cooking_camp_solo(void);
/* 1 when the session kept the game's camp tutorial. */
int debug_cooking_camp_tutorial_kept(void);
int debug_cooking_tutorial_keep(const char *value);
const char *debug_cooking_camp_state_name(void);

#ifdef __cplusplus
}
#endif

#endif
