/* Stop Cooking Timer: while on, the Cooking Camp's countdown keeps its value. Only the decrement in the shared timer
 * update is neutralised, and only for the camp's own timer; the camp, the timer display, its pause and the camp's own
 * early end run as the game has them. */
#ifndef DCP_COOKING_TIMER_H
#define DCP_COOKING_TIMER_H

#include <stddef.h>
#include <stdint.h>

#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t site; /* the timer update's `dec eax; mov [rbx+0x610],eax` */
    uint8_t original[GUEST_HOOK_MAX_LENGTH];
} CookingTimerSite;

enum { COOKING_TIMER_SITE_LENGTH = 8 };

void cooking_timer_set_enabled(int enabled);
int cooking_timer_enabled(void);

/* NULL when the timer update holds the verified code exactly once (and where the build's executable has it), else why
 * not. Reads the unpatched image. */
const char *cooking_timer_locate(const uint8_t *image, uint64_t size, const char *game, CookingTimerSite *site);
/* 1 for a build whose executable was read (its site is pinned), 0 for a supported build that is searched. */
int cooking_timer_build_known(const char *game);
size_t cooking_timer_stub_bytes(const char *game);
/* `camp_hooked`: the AI Cooking camp manager frame is installed; it reports the camp's timer through
 * cooking_timer_camp_frame (ai_cooking_set_camp_observer). `site` NULL: not located, `failure` says why. */
int cooking_timer_install(uint8_t *image, uint64_t size, uint64_t entry, const char *game, int online, int camp_hooked,
                          const CookingTimerSite *site, const char *failure, uint8_t *stubs, size_t stubs_size);
int cooking_timer_available(void);

/* Every camp manager frame: the camp's timer object (0 when the camp is not readable), its frames, whether the manager
 * is in its cooking phase and whether a remote player is seated. Game thread. */
void cooking_timer_camp_frame(uint64_t timer, int frames_left, int cooking, int remote);
/* Called once per camp, the first time the countdown was actually held. */
void cooking_timer_set_assist_observer(void (*observer)(void));
/* Connects the camp's two observers and the timer's views of the camp, for every platform's startup: `ai_assist` hears the
 * first dish an AI companion serves in a camp, `timer_assist` the first held decrement. Either may be null. */
void cooking_assist_wire(void (*ai_assist)(void), void (*timer_assist)(void));

typedef struct {
    uint64_t timer;
    int held;            /* the last decrement was held */
    int assisted;        /* this camp reported assistance */
    unsigned held_frames; /* decrements held in this camp */
    int frozen_at, resumed_at;
} CookingTimerCamp;
void cooking_timer_camp_state(CookingTimerCamp *out);
/* 1 while the hook is installed and is holding this camp's countdown now: the setting is on, the camp is offline, in
 * its cooking phase with no remote player seated, and the countdown has not ended. Not the setting alone. */
int cooking_timer_holding(uint64_t timer);

/* For the tests: selects a build and installs nothing; runs the hook's handler on host registers. */
int cooking_timer_select_build_for_tests(const char *game, int online);
void cooking_timer_run_hook_for_tests(GuestRegs *regs);

#ifdef __cplusplus
}
#endif

#endif
