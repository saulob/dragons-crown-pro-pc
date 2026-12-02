/* Native high refresh rate. The game's render thread (RenderDLThread) draws each simulation tick's draw lists through its
 * four RenderDLThreadLocal workers and flips once. With these hooks it draws the same tick 2-4 times: first the frames
 * between the previous tick and this one, then the tick's own frame, unchanged, at the original cadence slot. An
 * interpolated frame is the game's own draw of this tick's lists with each model part found in both ticks moved to
 * its interpolated screen transform; everything else draws as the tick has it. The tick's per-frame data is restored
 * before each later frame, the draw lists are cleared and the NP callbacks pumped only by the tick's own frame, and the
 * main thread (simulation, input, audio, network, saves) is never touched. */
#ifndef DCP_NATIVE_FRAMES_H
#define DCP_NATIVE_FRAMES_H

#include <stddef.h>
#include <stdint.h>

#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NATIVE_FRAMES_MAX 4
#define NATIVE_FRAMES_HOOKS 7

typedef struct {
    uint32_t part_queue;  /* part builder: the set being filled is read; rbx = command, r14 = the part */
    uint32_t kick_call;   /* frame commit: the call that hands the tick to the render thread; r14 = frame object */
    uint64_t ring;        /* the per-frame command ring the commit marks */
    uint32_t clear_call;  /* render thread: sceKernelClearEventFlag before the wait for a tick */
    uint32_t wait_call;   /* render thread: sceKernelWaitEventFlag */
    uint32_t begin_call;  /* render thread: the frame begin, once per drawn frame; rbx = the tick's job */
    uint32_t reset_call;  /* render worker: the draw list reset after a set is drawn */
    uint32_t np_call;     /* frame end: sceNpCheckCallback */
} NativeFramesSites;

/* The sites of a supported build ("CUSA10454-1.00"); 1 when found. Every window must appear exactly once, where the
 * build's table has it, and keep its relations; `failure` names the first that does not. NULL or an unknown game: 0. */
int native_frames_locate(const uint8_t *image, uint64_t size, const char *game, NativeFramesSites *sites, char *failure,
                         size_t failure_size);

size_t native_frames_stub_bytes(void);

/* Installs every hook or none; 1 when installed. `frames_per_tick` 2..NATIVE_FRAMES_MAX. */
int native_frames_install(uint8_t *image, uint64_t size, uint64_t entry, const char *game, int frames_per_tick,
                          uint8_t *stubs, size_t stubs_size);

/* The render thread's clock and sleep (nanoseconds); the loader passes a precise sleep. */
void native_frames_set_timing(uint64_t (*now_ns)(void), void (*sleep_ns)(uint64_t));

/* The handlers' state for `frames_per_tick` and a ring at `ring` (what install sets up), for tests. */
int native_frames_prepare(int frames_per_tick, uint64_t ring);

void GUEST_HOOK_ABI native_frames_part_hook(GuestRegs *regs);
void GUEST_HOOK_ABI native_frames_kick_hook(GuestRegs *regs);
void GUEST_HOOK_ABI native_frames_clear_hook(GuestRegs *regs);
void GUEST_HOOK_ABI native_frames_wait_hook(GuestRegs *regs);
void GUEST_HOOK_ABI native_frames_begin_hook(GuestRegs *regs);
void GUEST_HOOK_ABI native_frames_reset_hook(GuestRegs *regs);
void GUEST_HOOK_ABI native_frames_np_hook(GuestRegs *regs);

/* Row-vector 4x4 matrices, as the game stores them. */
void native_frames_multiply(const float a[16], const float b[16], float out[16]);
/* 0 when `m` is not affine or not invertible. */
int native_frames_invert_affine(const float m[16], float out[16]);
/* Whether one part's screen transform moved little enough between two ticks to be the same motion. */
int native_frames_similar(const float previous[16], const float current[16]);
/* Whether a pass's view projection jumped between two ticks (a camera cut). */
int native_frames_camera_cut(const float previous[16], const float current[16]);
/* The part matrix that draws at `alpha` between the two screen transforms through `inverse_view_projection`. */
void native_frames_interpolate(const float previous[16], const float current[16], const float inverse_view_projection[16],
                               float alpha, float out[16]);
/* The frames that fit in one tick of `period_ns` when each takes `render_ns`, up to `target`. The count actually drawn is
 * also held below the target for a while after a tick runs late, and raised again one frame at a time. */
int native_frames_fit(int target, double period_ns, double render_ns);
/* When frame `index` of `frames` starts, from the tick's start. */
uint64_t native_frames_slot_ns(uint64_t tick_start_ns, double period_ns, int index, int frames);

typedef struct {
    uint64_t ticks;          /* simulation ticks of the handed-over frames */
    uint64_t kicks;          /* frames the main thread handed to the render thread */
    uint64_t renders;        /* frames the render thread drew */
    uint64_t interpolated;   /* of which interpolated */
    uint64_t parts_moved;    /* part transforms interpolated */
    uint64_t parts_held;     /* parts drawn as the tick has them: new, ambiguous or without a previous tick */
    uint64_t parts_rejected; /* parts whose motion looked like a teleport, flip or cut */
    uint64_t camera_cuts;    /* passes not interpolated because their camera jumped */
    uint64_t fallback_budget, fallback_previous, fallback_snapshot; /* ticks drawn below the target, and why */
    uint64_t late;           /* ticks whose last frame ended past the next tick's start */
    uint64_t render_ns;      /* time spent drawing frames */
    uint64_t reports;        /* 5-second summaries written to the log */
    uint64_t fallback_cap, fallback_fit; /* of fallback_budget: held below by late ticks, or by the draw time */
    uint64_t step_downs, step_ups;       /* changes of the frame count the deadlines sustain */
    uint64_t drawn[NATIVE_FRAMES_MAX];   /* ticks drawn with 1..NATIVE_FRAMES_MAX frames */
} NativeFramesStats;

void native_frames_stats(NativeFramesStats *out);

#ifdef __cplusplus
}
#endif

#endif
