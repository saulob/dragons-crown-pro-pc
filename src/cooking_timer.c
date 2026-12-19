#include "cooking_timer.h"

#include "ai_cooking.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define LOG "Stop Cooking Timer: "
#define ANY (-1)

/* The shared timer update (vtable slot of every timer widget):
 *   if (!paused && frames > 0) { display(+0x340, 0, 0); if (frames) frames--; } else display(+0x340, 0, 1);
 * Hooked at the decrement alone, so the display keeps its running look and every other timer is left as it is. */
static const short kTimerUpdate[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0xc5, 0xfa, 0x10, 0x05, ANY,  ANY,  ANY,  ANY,  0x48, 0x89, 0xfb,
    0x48, 0x8d, 0xbb, 0x00, 0x01, 0x00, 0x00, 0xe8, ANY,  ANY,  ANY,  ANY,  0x80, 0xbb, 0x14, 0x06, 0x00, 0x00,
    0x00, 0x75, 0x30, 0x83, 0xbb, 0x10, 0x06, 0x00, 0x00, 0x00, 0x7e, 0x27, 0x4c, 0x8d, 0xb3, 0x40, 0x03, 0x00,
    0x00, 0x31, 0xf6, 0x31, 0xd2, 0x4c, 0x89, 0xf7, 0xe8, ANY,  ANY,  ANY,  ANY,  0x8b, 0x83, 0x10, 0x06, 0x00,
    0x00, 0x85, 0xc0, 0x74, 0x23, 0xff, 0xc8, 0x89, 0x83, 0x10, 0x06, 0x00, 0x00, 0xeb, 0x19, 0x48, 0x81, 0xc3,
    0x40, 0x03, 0x00, 0x00, 0x31, 0xf6, 0xba, 0x01, 0x00, 0x00, 0x00, 0x48, 0x89, 0xdf, 0xe8, ANY,  ANY,  ANY,
    ANY,  0x49, 0x89, 0xde, 0x4c, 0x89, 0xf7, 0x5b, 0x41, 0x5e, 0x5d, 0xe9};
enum { DECREMENT_FROM_START = 0x4d };
static const uint8_t kDecrement[COOKING_TIMER_SITE_LENGTH] = {0xff, 0xc8, 0x89, 0x83, 0x10, 0x06, 0x00, 0x00};

typedef struct {
    const char *game;
    uint32_t site; /* 0: searched at startup */
} KnownBuild;

static const KnownBuild kBuilds[] = {
    {"CUSA10454-1.00", 0x4c1fdd}, {"CUSA10454-1.01", 0x4c1fdd}, {"CUSA07001-1.00", 0x4c022d},
    {"CUSA07001-1.02", 0x4c065d}, {"CUSA07001-1.03", 0x4c071d}, {"CUSA10209-1.00", 0x4c039d},
    {"CUSA10209-1.02", 0},        {"CUSA10487-1.03", 0},
};

/* A camp frame older than this no longer vouches for its timer object: the camp has ended. */
enum { CAMP_FRESH_MS = 2000, FRAMES_PER_SECOND = 60 };

static atomic_int setting;
static int installed, online_session;
static void (*assist_observer)(void);

/* Game thread only: the camp manager frame and the timer update run there. */
typedef struct {
    uint64_t timer, seen_ms;
    int frames_left, remote, cooking;
    int held, assisted, remote_logged, summarized, frozen_at, resumed_at;
    unsigned held_frames;
} Camp;
static Camp camp;

static const KnownBuild *find_build(const char *game) {
    for (size_t i = 0; game && i < sizeof(kBuilds) / sizeof(kBuilds[0]); ++i)
        if (!strcmp(game, kBuilds[i].game)) return &kBuilds[i];
    return NULL;
}

static uint64_t now_ms(void) {
    struct timespec t;
    return timespec_get(&t, TIME_UTC) ? (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u : 0;
}

static double seconds(int frames) {
    return frames / (double)FRAMES_PER_SECOND;
}

void cooking_timer_set_enabled(int enabled) {
    atomic_store(&setting, enabled != 0);
}

int cooking_timer_enabled(void) {
    return atomic_load(&setting);
}

void cooking_timer_set_assist_observer(void (*observer)(void)) {
    assist_observer = observer;
}

void cooking_assist_wire(void (*ai_assist)(void), void (*timer_assist)(void)) {
    ai_cooking_set_assist_observer(ai_assist);
    cooking_timer_set_assist_observer(timer_assist);
    ai_cooking_set_camp_observer(cooking_timer_camp_frame);
    ai_cooking_set_time_frozen_query(cooking_timer_holding);
}

int cooking_timer_available(void) {
    return installed;
}

int cooking_timer_build_known(const char *game) {
    const KnownBuild *known = find_build(game);
    return known && known->site != 0;
}

size_t cooking_timer_stub_bytes(const char *game) {
    return find_build(game) ? guest_hook_stub_size() : 0;
}

static int window_at(const uint8_t *image, uint64_t size, uint64_t at) {
    const size_t count = sizeof(kTimerUpdate) / sizeof(*kTimerUpdate);
    if (at > size || size - at < count) return 0;
    for (size_t i = 0; i < count; ++i)
        if (kTimerUpdate[i] != ANY && image[at + i] != (uint8_t)kTimerUpdate[i]) return 0;
    return 1;
}

const char *cooking_timer_locate(const uint8_t *image, uint64_t size, const char *game, CookingTimerSite *out) {
    const KnownBuild *known = find_build(game);
    memset(out, 0, sizeof(*out));
    if (!known) return "not a supported build";
    if (!image) return "no game image";
    const size_t count = sizeof(kTimerUpdate) / sizeof(*kTimerUpdate);
    uint64_t found = 0;
    int matches = 0;
    for (const uint8_t *p = image, *end = size >= count ? image + (size - count) + 1 : image;
         matches < 2 && p < end && (p = memchr(p, kTimerUpdate[0], (size_t)(end - p))); ++p) {
        if (!window_at(image, size, (uint64_t)(p - image))) continue;
        if (!matches++) found = (uint64_t)(p - image);
    }
    if (matches != 1) return matches ? "the timer update was found more than once" : "the timer update was not found";
    const uint64_t site = found + DECREMENT_FROM_START;
    if (known->site && site != known->site) return "the timer update is not where this build's executable has it";
    out->site = (uint32_t)site;
    memcpy(out->original, image + site, COOKING_TIMER_SITE_LENGTH);
    return memcmp(out->original, kDecrement, sizeof(kDecrement)) ? "the timer decrement differs" : NULL;
}

static void report_assist(void) {
    if (camp.assisted) return;
    camp.assisted = 1;
    printf(LOG "assistance recorded for this camp (party): its buffs and score no longer rank\n");
    if (assist_observer) assist_observer();
}

static void hold(uint32_t frames) {
    if (!camp.held) {
        camp.frozen_at = (int)frames;
        printf(LOG "countdown frozen at %u frames (%.1f s)\n", frames, seconds((int)frames));
    }
    camp.held = 1;
    ++camp.held_frames;
    report_assist();
}

static void release(uint32_t frames) {
    if (!camp.held) return;
    camp.held = 0;
    camp.resumed_at = (int)frames;
    printf(LOG "countdown resumes from %u frames (%.1f s) after %u held frames\n", frames, seconds((int)frames),
           camp.held_frames);
}

/* `dec eax; mov [rbx+0x610],eax` with rbx the timer and eax its frames (> 0 here). A held decrement raises eax first,
 * so the store writes the value back unchanged; the next instruction is a jmp, so the flags dec leaves are not read. */
static void GUEST_HOOK_ABI decrement_hook(GuestRegs *regs) {
    const uint64_t timer = regs->rbx;
    const uint32_t frames = (uint32_t)regs->rax;
    if (!timer || timer != camp.timer || now_ms() - camp.seen_ms > CAMP_FRESH_MS || (int)frames != camp.frames_left)
        return;
    if (online_session || camp.remote || !camp.cooking || !cooking_timer_enabled()) {
        release(frames);
        return;
    }
    hold(frames);
    regs->rax = (uint32_t)(frames + 1u);
}

static void summarize(void) {
    if (!camp.timer || camp.summarized) return;
    camp.summarized = 1;
    printf(LOG "camp countdown ended at %d frames: %u decrements held, assistance %s\n", camp.frames_left,
           camp.held_frames, camp.assisted ? "recorded" : "not used");
}

void cooking_timer_camp_frame(uint64_t timer, int frames_left, int cooking, int remote) {
    if (!installed) return;
    if (timer != camp.timer) {
        summarize();
        memset(&camp, 0, sizeof(camp));
        if (!timer) return;
        camp.timer = timer;
        printf(LOG "camp timer at %d frames (%.1f s), setting %s%s\n", frames_left, seconds(frames_left),
               cooking_timer_enabled() ? "on" : "off", online_session ? ", Online Play (countdown runs)" : "");
    }
    camp.seen_ms = now_ms();
    camp.frames_left = frames_left;
    camp.cooking = cooking;
    camp.remote = remote;
    if (remote && !camp.remote_logged++) puts(LOG "a remote player is seated; the countdown runs in online camps");
    if (frames_left <= 0) summarize();
}

void cooking_timer_camp_state(CookingTimerCamp *out) {
    out->timer = camp.timer;
    out->held = camp.held;
    out->assisted = camp.assisted;
    out->held_frames = camp.held_frames;
    out->frozen_at = camp.frozen_at;
    out->resumed_at = camp.resumed_at;
}

int cooking_timer_holding(uint64_t timer) {
    return installed && cooking_timer_enabled() && !online_session && timer && timer == camp.timer && camp.cooking &&
           !camp.remote && camp.frames_left > 0;
}

int cooking_timer_install(uint8_t *image, uint64_t size, uint64_t entry, const char *game, int online, int camp_hooked,
                          const CookingTimerSite *site, const char *failure, uint8_t *stubs, size_t stubs_size) {
    installed = 0;
    memset(&camp, 0, sizeof(camp));
    if (!find_build(game)) {
        printf(LOG "unavailable for %s: not a supported build\n", game ? game : "an unknown game build");
        return 0;
    }
    if (online) {
        puts(LOG "unavailable while Online Play is on (offline camps only)");
        return 0;
    }
    if (!camp_hooked) {
        printf(LOG "unavailable for %s: the camp manager frame is not hooked (AI Companion Cooking's camp sites)\n", game);
        return 0;
    }
    if (!site) {
        printf(LOG "unavailable for %s: %s\n", game, failure && *failure ? failure : "the timer update was not located");
        return 0;
    }
    GuestHook hook = {"cooking timer decrement", site->site, COOKING_TIMER_SITE_LENGTH, {0}, decrement_hook};
    memcpy(hook.original, site->original, COOKING_TIMER_SITE_LENGTH);
    size_t bad = 0;
    const GuestHookStatus status = guest_hooks_install(image, size, entry, NULL, &hook, 1, stubs, stubs_size, &bad);
    if (status != GUEST_HOOK_OK) {
        printf(LOG "unavailable for %s: %s\n", game, guest_hook_status_text(status));
        return 0;
    }
    online_session = 0;
    installed = 1;
    printf(LOG "available (%s, timer decrement at 0x%x, %s), setting %s\n", game, site->site,
           cooking_timer_build_known(game) ? "as in this build's executable" : "located and verified at startup",
           cooking_timer_enabled() ? "on" : "off");
    return 1;
}

int cooking_timer_select_build_for_tests(const char *game, int online) {
    memset(&camp, 0, sizeof(camp));
    installed = find_build(game) != NULL;
    online_session = online != 0;
    return installed;
}

void cooking_timer_run_hook_for_tests(GuestRegs *regs) {
    if (installed) decrement_hook(regs);
}
