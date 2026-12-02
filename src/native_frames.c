#include "native_frames.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dcpgpu.h"

/* The video core provides the real ones; these keep the unit tests free of it. */
__attribute__((weak)) int dcpgpu_native_frames_allowed(void) {
    return NATIVE_FRAMES_MAX;
}

__attribute__((weak)) void dcpgpu_present_counts(DcpPresentCounts *out) {
    memset(out, 0, sizeof(*out));
}

__attribute__((weak)) int dcpgpu_vsync_enabled(void) {
    return 0;
}

#define ANY (-1)

enum {
    PASS_SIZE = 0xb30,
    PASS_SET_INDEX = 0xb20,
    PASS_SETS = 0x2b0,
    SET_SIZE = 0x2d0,
    SET_HEADER = 0x2a8,
    SET_VIEW_PROJECTION = 0x1c0,
    SET_BUCKETS = 0x2b0,
    BUCKET_SIZE = 0x20,
    BUCKET_BEGIN = 0x8,
    BUCKET_END = 0x10,
    NODE_MATRIX = 0x10,
    NODE_MATRIX_END = 0x50,
    JOB_PASSES = 0x8,
    FRAME_JOB = 0x18,
    FRAME_TICKS = 0x244,
    RING_BASE = 0x8,
    RING_SIZE = 0x18,
    RING_HEAD = 0x20,
    RING_FRAME_START = 0x28,
    MAX_PASSES = 512,
    MAX_BUCKETS = 1 << 15,
    MAX_NODES = 1 << 19,
    PART_SLOTS = 1 << 15,
    TRANSFORM_SLOTS = 1 << 15,
    MAX_MOVES = 1 << 14,
    MAX_RENDER_SAMPLES = 2048,
};

#define MAX_RING_COPY ((uint64_t)64 << 20)
#define MARGIN_NS 1.5e6
#define SPIN_NS 300000ull
#define TICK_NS (1e9 / 59.94)
#define STATS_WINDOW_NS 5000000000ull
#define LATE_NS (MARGIN_NS / 3)

/* A late tick holds the game's next tick back, so it lowers the frame count by one for RETRY_TICKS (2 s); a raise that
 * runs late within PROBE_TICKS doubles that wait, up to about a minute, so an unsustainable count is retried rarely. */
enum { RETRY_TICKS = 120, RETRY_TICKS_MAX = RETRY_TICKS << 5, PROBE_TICKS = 300 };

/* ---- the sites */

/* Part builder, from the pass lookup to the queue call's set address. */
static const short kPartWindow[] = {
    0xe8, ANY, ANY, ANY, ANY,                       /* call: the renderer */
    0x48, 0x8b, 0x78, 0x40,                         /* mov rdi,[rax+0x40] */
    0x41, 0x0f, 0xbf, 0xb6, 0xc4, 0x00, 0x00, 0x00, /* movsx esi,word [r14+0xc4]: the part's pass */
    0xe8, ANY, ANY, ANY, ANY,                       /* call: the pass */
    0x48, 0x89, 0xde,                               /* mov rsi,rbx: the command */
    0x48, 0x85, 0xc0, 0x74, ANY,
    0x48, 0x8b, 0x55, 0xa0,
    0x41, 0xf6, 0x84, 0x24, 0xba, 0x00, 0x00, 0x00, 0x20, 0x74, ANY,
    0x8b, 0x8a, 0xb8, 0x00, 0x00, 0x00, 0x89, 0x4e, 0x54,
    0x0f, 0xb6, 0x88, 0x20, 0x0b, 0x00, 0x00,       /* movzx ecx,byte [rax+0xb20]: hooked */
    0x8b, 0x92, 0xb4, 0x00, 0x00, 0x00,
    0x48, 0x69, 0xc9, 0xd0, 0x02, 0x00, 0x00,
    0x48, 0x8d, 0xbc, 0x08, 0xb0, 0x02, 0x00, 0x00, /* lea rdi,[rax+rcx+0x2b0]: the queue call follows */
};
enum { PART_HOOK = 0x36, PART_HOOK_LENGTH = 7 };

/* Frame commit: the end of the per-pass copy loop, the render kick and the ring's frame marks. */
static const short kKickWindow[] = {
    0x49, 0x81, 0xc5, 0x30, 0x0b, 0x00, 0x00,       /* add r13,0xb30 */
    0x41, 0xff, 0xcc, 0x75, ANY,
    0x48, 0x8b, 0x7d, 0xc0, 0x48, 0x8b, 0x75, 0xc8,
    0xe8, ANY, ANY, ANY, ANY,                       /* call: the kick */
    0x4d, 0x89, 0xf7, 0x4c, 0x8b, 0x75, 0xb8,
    0x48, 0x8d, 0x05, ANY, ANY, ANY, ANY,           /* lea rax,[ring] */
    0x48, 0x8b, 0x48, 0x20,                         /* mov rcx,[rax+0x20]: head */
    0x48, 0x8b, 0x70, 0x28,                         /* mov rsi,[rax+0x28]: this frame's start */
    0x48, 0x89, 0xca, 0x48, 0x89, 0x70, 0x30,
    0x49, 0xc7, 0x87, 0xe8, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x39, 0xce, 0x73, 0x05, 0x48, 0x29, 0xf2, 0xeb, 0x15, 0x48, 0x29, 0xf2, 0x73, 0x17,
    0x48, 0x8b, 0x70, 0x08,                         /* mov rsi,[rax+0x8]: base */
    0x8b, 0x78, 0x18,                               /* mov edi,[rax+0x18]: size */
};
enum { KICK_CALL = 0x14, KICK_RING_LEA = 0x20, KICK_TICKS = 0x96 };
static const short kTicksCompare[] = {0x41, 0x83, 0xbf, 0x44, 0x02, 0x00, 0x00, 0x01}; /* cmp dword [r15+0x244],1 */

/* Render thread loop: clear and wait for a tick, then begin the frame and read the job's passes. */
static const short kRenderWindow[] = {
    0xe8, ANY, ANY, ANY, ANY,
    0x49, 0x8b, 0x9f, 0x58, 0x05, 0x00, 0x00,       /* mov rbx,[r15+0x558]: the event flag */
    0x31, 0xf6, 0x49, 0x89, 0xc5, 0x48, 0x89, 0xdf,
    0xe8, ANY, ANY, ANY, ANY,                       /* call sceKernelClearEventFlag */
    0xbe, 0x01, 0x00, 0x00, 0x00, 0xba, 0x01, 0x00, 0x00, 0x00, 0x31, 0xc9, 0x45, 0x31, 0xc0, 0x48, 0x89, 0xdf,
    0xe8, ANY, ANY, ANY, ANY,                       /* call sceKernelWaitEventFlag */
    0x49, 0x8b, 0x9f, 0x40, 0x05, 0x00, 0x00,       /* mov rbx,[r15+0x540]: the job */
    0x48, 0x85, 0xdb, 0x74, ANY, 0x4c, 0x89, 0xef,
    0xe8, ANY, ANY, ANY, ANY,                       /* call: frame begin */
    0x41, 0xc6, 0x85, 0x10, 0x2b, 0x01, 0x00, 0x01,
    0x48, 0xb8, 0x7b, 0xae, 0x62, 0xd9, 0xf8, 0x66, 0x68, 0xed,
    0xc5, 0xf8, 0x57, 0xc0,
    0x4c, 0x8b, 0x73, 0x08,                         /* mov r14,[rbx+0x8]: the passes */
    0x4c, 0x8b, 0x5b, 0x10,
};
enum { RENDER_CLEAR = 0x14, RENDER_WAIT = 0x2b, RENDER_BEGIN = 0x3f, RENDER_END_FRAME_CALL = -0x19 };

/* Render worker: after drawing a set, its draw lists are reset. */
static const short kWorkerWindow[] = {
    0xe8, ANY, ANY, ANY, ANY,                       /* call: draw the set */
    0x43, 0x0f, 0xb6, 0x84, 0x34, 0x20, 0x0b, 0x00, 0x00,
    0x8d, 0x48, 0x02, 0x49, 0x0f, 0xaf, 0xcd, 0x48, 0xc1, 0xe9, 0x21, 0x8d, 0x0c, 0x49, 0xf7, 0xd9,
    0x8d, 0x44, 0x08, 0x02,                         /* (index + 2) % 3: the set being drawn */
    0x48, 0x69, 0xc0, 0xd0, 0x02, 0x00, 0x00, 0x4c, 0x01, 0xe0,
    0x49, 0x8d, 0xbc, 0x06, 0xb0, 0x02, 0x00, 0x00,
    0xe8, ANY, ANY, ANY, ANY,                       /* call: reset */
};
enum { WORKER_RESET = 0x34 };
static const short kResetBody[] = {0x48, 0x8b, 0x87, 0xb0, 0x02, 0x00, 0x00, 0x48, 0x8b, 0x8f, 0xb8, 0x02, 0x00, 0x00};

/* Frame end: the NP callback pump before the frame's command buffer and flip. */
static const short kEndFrameWindow[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x83, 0xec, 0x10,
    0x4c, 0x8b, 0x35, ANY, ANY, ANY, ANY,
    0x48, 0x89, 0xfb, 0x49, 0x8b, 0x06, 0x48, 0x89, 0x45, 0xe8,
    0xe8, ANY, ANY, ANY, ANY,                       /* call sceNpCheckCallback */
    0x48, 0x89, 0xdf,
    0xe8, ANY, ANY, ANY, ANY,                       /* call: command buffer and flip */
};
enum { END_FRAME_NP = 0x1c };

typedef struct {
    const char *game;
    uint32_t part, kick, render, worker, end_frame;
} BuildWindows;

#define SEARCHED 0 /* no local executable: the windows are where the signatures find them */

static const BuildWindows kBuilds[] = {
    {"CUSA10454-1.00", 0x5752ba, 0x5a20b6, 0x59cfee, 0x59c5da, 0x59a1e0},
    {"CUSA10454-1.01", 0x5752ba, 0x5a20b6, 0x59cfee, 0x59c5da, 0x59a1e0},
    {"CUSA07001-1.00", 0x57335a, 0x5a0146, 0x59b07e, 0x59a66a, 0x598280},
    {"CUSA07001-1.02", 0x57328a, 0x5a0096, 0x59afce, 0x59a5ba, 0x5981b0},
    {"CUSA07001-1.03", 0x57334a, 0x5a0146, 0x59b07e, 0x59a66a, 0x598270},
    {"CUSA10209-1.00", 0x5733ba, 0x5a01a6, 0x59b0de, 0x59a6ca, 0x5982e0},
    {"CUSA10209-1.02", SEARCHED, SEARCHED, SEARCHED, SEARCHED, SEARCHED},
    {"CUSA10487-1.03", SEARCHED, SEARCHED, SEARCHED, SEARCHED, SEARCHED},
};

static int shape_at(const uint8_t *image, uint64_t size, uint64_t at, const short *shape, size_t count) {
    if (at > size || size - at < count) return 0;
    for (size_t i = 0; i < count; ++i)
        if (shape[i] != ANY && image[at + i] != (uint8_t)shape[i]) return 0;
    return 1;
}

static int find_once(const uint8_t *image, uint64_t size, const short *shape, size_t count, uint64_t *found) {
    int matches = 0;
    for (uint64_t at = 0; at + count <= size; ++at) {
        if (image[at] != (uint8_t)shape[0] || !shape_at(image, size, at, shape, count)) continue;
        if (++matches > 1) return matches;
        *found = at;
    }
    return matches;
}

static int rel32_target(const uint8_t *image, uint64_t size, uint64_t at, uint64_t length, uint64_t *target) {
    if (at > size || size - at < length) return 0;
    int32_t displacement;
    memcpy(&displacement, image + at + length - 4, 4);
    const int64_t to = (int64_t)(at + length) + displacement;
    if (to < 0 || (uint64_t)to >= size) return 0;
    *target = (uint64_t)to;
    return 1;
}

static int is_call(const uint8_t *image, uint64_t size, uint64_t at, uint64_t *target) {
    return at < size && image[at] == 0xe8 && rel32_target(image, size, at, 5, target);
}

static int is_import_stub(const uint8_t *image, uint64_t size, uint64_t at) {
    return at + 6 <= size && image[at] == 0xff && image[at + 1] == 0x25;
}

static int fail(char *failure, size_t failure_size, const char *text) {
    if (failure && failure_size) snprintf(failure, failure_size, "%s", text);
    return 0;
}

static int window(const uint8_t *image, uint64_t size, const char *name, const short *shape, size_t count,
                  uint32_t expected, uint64_t *found, char *failure, size_t failure_size) {
    char text[160];
    const int matches = find_once(image, size, shape, count, found);
    if (matches != 1) {
        snprintf(text, sizeof(text), "%s found %d times", name, matches);
        return fail(failure, failure_size, text);
    }
    if (expected != SEARCHED && *found != expected) {
        snprintf(text, sizeof(text), "%s at 0x%llx, not where the build has it", name, (unsigned long long)*found);
        return fail(failure, failure_size, text);
    }
    return 1;
}

#define WINDOW(name, shape, expected, found) \
    window(image, size, name, shape, sizeof(shape) / sizeof(*(shape)), expected, found, failure, failure_size)

int native_frames_locate(const uint8_t *image, uint64_t size, const char *game, NativeFramesSites *sites, char *failure,
                         size_t failure_size) {
    memset(sites, 0, sizeof(*sites));
    const BuildWindows *build = NULL;
    for (size_t i = 0; game && i < sizeof(kBuilds) / sizeof(*kBuilds); ++i)
        if (!strcmp(game, kBuilds[i].game)) build = &kBuilds[i];
    if (!build) return fail(failure, failure_size, "not a supported build");
    uint64_t part, kick, render, worker, end_frame;
    if (!WINDOW("part queue", kPartWindow, build->part, &part) || !WINDOW("frame commit", kKickWindow, build->kick, &kick) ||
        !WINDOW("render thread loop", kRenderWindow, build->render, &render) ||
        !WINDOW("render worker", kWorkerWindow, build->worker, &worker) ||
        !WINDOW("frame end", kEndFrameWindow, build->end_frame, &end_frame))
        return 0;
    uint64_t target = 0;
    if (render < 0x19 || !is_call(image, size, render + RENDER_END_FRAME_CALL, &target) || target != end_frame)
        return fail(failure, failure_size, "the render loop does not end its frames with the frame end");
    uint64_t clear, wait, np, reset;
    if (!is_call(image, size, render + RENDER_CLEAR, &clear) || !is_import_stub(image, size, clear) ||
        !is_call(image, size, render + RENDER_WAIT, &wait) || !is_import_stub(image, size, wait) ||
        !is_call(image, size, end_frame + END_FRAME_NP, &np) || !is_import_stub(image, size, np))
        return fail(failure, failure_size, "an event flag or NP call is not an import");
    if (!is_call(image, size, worker + WORKER_RESET, &reset) ||
        !shape_at(image, size, reset, kResetBody, sizeof(kResetBody) / sizeof(*kResetBody)))
        return fail(failure, failure_size, "the worker's reset is not the draw list reset");
    if (!shape_at(image, size, kick + KICK_TICKS, kTicksCompare, sizeof(kTicksCompare) / sizeof(*kTicksCompare)))
        return fail(failure, failure_size, "the frame commit does not read the tick count");
    uint64_t ring = 0;
    if (!rel32_target(image, size, kick + KICK_RING_LEA, 7, &ring) || ring + RING_FRAME_START + 8 > size)
        return fail(failure, failure_size, "the command ring is outside the image");
    sites->part_queue = (uint32_t)(part + PART_HOOK);
    sites->kick_call = (uint32_t)(kick + KICK_CALL);
    sites->ring = ring;
    sites->clear_call = (uint32_t)(render + RENDER_CLEAR);
    sites->wait_call = (uint32_t)(render + RENDER_WAIT);
    sites->begin_call = (uint32_t)(render + RENDER_BEGIN);
    sites->reset_call = (uint32_t)(worker + WORKER_RESET);
    sites->np_call = (uint32_t)(end_frame + END_FRAME_NP);
    return 1;
}

size_t native_frames_stub_bytes(void) {
    return NATIVE_FRAMES_HOOKS * guest_hook_stub_size();
}

/* ---- matrices */

void native_frames_multiply(const float a[16], const float b[16], float out[16]) {
    float r[16];
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column) {
            double sum = 0.0;
            for (int k = 0; k < 4; ++k) sum += (double)a[row * 4 + k] * b[k * 4 + column];
            r[row * 4 + column] = (float)sum;
        }
    memcpy(out, r, sizeof(r));
}

static int affine(const float m[16]) {
    for (int i = 0; i < 16; ++i)
        if (!isfinite(m[i])) return 0;
    return fabsf(m[3]) < 1e-6f && fabsf(m[7]) < 1e-6f && fabsf(m[11]) < 1e-6f && fabsf(m[15] - 1.0f) < 1e-6f;
}

int native_frames_invert_affine(const float m[16], float out[16]) {
    if (!affine(m)) return 0;
    const double a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], k = m[10];
    const double det = a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g);
    if (!isfinite(det) || fabs(det) < 1e-30) return 0;
    const double inv[9] = {(e * k - f * h) / det, (c * h - b * k) / det, (b * f - c * e) / det,
                           (f * g - d * k) / det, (a * k - c * g) / det, (c * d - a * f) / det,
                           (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
    float r[16] = {0};
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column) r[row * 4 + column] = (float)inv[row * 3 + column];
    for (int column = 0; column < 3; ++column)
        r[12 + column] = (float)-(m[12] * inv[column] + m[13] * inv[3 + column] + m[14] * inv[6 + column]);
    r[15] = 1.0f;
    memcpy(out, r, sizeof(r));
    return 1;
}

static double block_norm(const float m[16]) {
    return sqrt((double)m[0] * m[0] + (double)m[1] * m[1] + (double)m[4] * m[4] + (double)m[5] * m[5]);
}

static double block_change(const float p[16], const float c[16]) {
    const double d0 = c[0] - p[0], d1 = c[1] - p[1], d4 = c[4] - p[4], d5 = c[5] - p[5];
    return sqrt(d0 * d0 + d1 * d1 + d4 * d4 + d5 * d5);
}

static double block_det(const float m[16]) {
    return (double)m[0] * m[5] - (double)m[1] * m[4];
}

/* Clip space is 2 wide: a quarter of the screen in one tick is a teleport, a respawn or a cut. */
static const double kMaxStep = 0.25, kMaxPartChange = 0.35, kMaxCameraChange = 0.1;

int native_frames_similar(const float previous[16], const float current[16]) {
    if (!affine(previous) || !affine(current)) return 0;
    if (fabs((double)current[12] - previous[12]) > kMaxStep || fabs((double)current[13] - previous[13]) > kMaxStep)
        return 0;
    const double det_p = block_det(previous), det_c = block_det(current);
    if (!(det_p * det_c > 0.0)) return 0;
    const double scale = fmax(block_norm(previous), block_norm(current));
    return block_change(previous, current) <= kMaxPartChange * scale;
}

int native_frames_camera_cut(const float previous[16], const float current[16]) {
    if (!affine(previous) || !affine(current)) return 1;
    if (fabs((double)current[12] - previous[12]) > kMaxStep || fabs((double)current[13] - previous[13]) > kMaxStep)
        return 1;
    const double scale = fmax(block_norm(previous), block_norm(current));
    return !(scale > 0.0) || block_change(previous, current) > kMaxCameraChange * scale;
}

void native_frames_interpolate(const float previous[16], const float current[16], const float inverse_view_projection[16],
                               float alpha, float out[16]) {
    float screen[16];
    for (int i = 0; i < 16; ++i) screen[i] = previous[i] + (current[i] - previous[i]) * alpha;
    native_frames_multiply(screen, inverse_view_projection, out);
}

/* ---- scheduling */

int native_frames_fit(int target, double period_ns, double render_ns) {
    for (int frames = target; frames > 1; --frames) {
        double end = 0.0;
        for (int j = 0; j < frames; ++j) end = fmax(j * period_ns / frames, end) + render_ns;
        if (end <= period_ns - MARGIN_NS) return frames;
    }
    return 1;
}

uint64_t native_frames_slot_ns(uint64_t tick_start_ns, double period_ns, int index, int frames) {
    return tick_start_ns + (uint64_t)(period_ns * index / (frames > 0 ? frames : 1));
}

/* ---- state */

typedef struct {
    uint64_t command, part;
    uint32_t generation;
} PartSlot;

typedef struct {
    PartSlot *slots;
    uint32_t generation, count;
} PartMap;

typedef struct {
    uint64_t part;
    uint32_t pass, generation, ambiguous;
    float screen[16];
} TransformSlot;

typedef struct {
    TransformSlot *slots;
    uint32_t generation, count;
} TransformTable;

typedef struct {
    uint64_t node;
    uint32_t pass;
    float previous[16], current[16];
} Move;

typedef struct {
    uint64_t candidate_node;
    uint64_t part;
    uint32_t pass;
} Candidate;

typedef struct {
    uint64_t bucket, begin, end, copy_at;
} BucketCopy;

typedef struct {
    uint64_t start, end, base, size, kick_ns, sequence;
    int32_t ticks, map;
} FrameInfo;

typedef struct {
    float view_projection[16], inverse[16];
    uint8_t invertible, cut, valid;
} PassView;

static struct {
    int frames_per_tick;
    uint64_t ring;
    uint64_t (*now)(void);
    void (*sleep)(uint64_t);
} config;

static PartMap part_maps[2];
static int building_map;
static FrameInfo handed;
static atomic_ullong handed_sequence;

static TransformTable tables[2];
static int current_table;
static PassView *pass_views[2];
static int previous_passes;
static Candidate *candidates;
static Move *moves;
static size_t move_count;
static uint8_t *ring_copy;
static uint64_t ring_copy_capacity, ring_pieces[2][2];
static uint8_t *header_copy;
static uint64_t header_sets[MAX_PASSES];
static size_t header_count;
static BucketCopy *bucket_copies;
static size_t bucket_count;
static uint64_t *node_copy;
static size_t node_count;

static atomic_int interpolating;
static atomic_ullong kicks_total, ticks_total;

static struct {
    int active, frames, index, have_previous, stalled;
    uint64_t tick_start, frame_start, last_kick, sequence;
    double period_ns, render_ns, longest_ns;
} render;

/* The frame count the deadlines sustain, below the setting's target; reset when the target or VSync changes. */
static struct {
    int target, vsync, cap;
    uint32_t retry, hold, probe;
} budget;

static NativeFramesStats counters;
static struct {
    uint64_t start;
    NativeFramesStats at_start;
    uint64_t ticks, kicks;
    DcpPresentCounts presents;
    double samples[MAX_RENDER_SAMPLES];
    size_t sample_count;
    double tick_ns_max;
} window_stats;

static uint64_t default_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

static void default_sleep(uint64_t ns) {
    struct timespec t = {(time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull)};
    nanosleep(&t, NULL);
}

void native_frames_set_timing(uint64_t (*now_ns)(void), void (*sleep_ns)(uint64_t)) {
    config.now = now_ns ? now_ns : default_now;
    config.sleep = sleep_ns ? sleep_ns : default_sleep;
}

static uint64_t now_ns(void) {
    return config.now ? config.now() : default_now();
}

/* A coarse sleep can return late, so it stops short and yields (a sleep of 0) for the rest. */
static void sleep_until(uint64_t when) {
    void (*sleep)(uint64_t) = config.sleep ? config.sleep : default_sleep;
    uint64_t now = now_ns();
    if (when > now + SPIN_NS) sleep(when - now - SPIN_NS);
    while (now_ns() < when) sleep(0);
}

int native_frames_prepare(int frames_per_tick, uint64_t ring) {
    if (frames_per_tick < 2 || frames_per_tick > NATIVE_FRAMES_MAX || !ring) return 0;
    for (int i = 0; i < 2; ++i) {
        if (!part_maps[i].slots) part_maps[i].slots = calloc(PART_SLOTS, sizeof(PartSlot));
        if (!tables[i].slots) tables[i].slots = calloc(TRANSFORM_SLOTS, sizeof(TransformSlot));
        if (!pass_views[i]) pass_views[i] = calloc(MAX_PASSES, sizeof(PassView));
        if (!part_maps[i].slots || !tables[i].slots || !pass_views[i]) return 0;
        memset(part_maps[i].slots, 0, PART_SLOTS * sizeof(PartSlot));
        memset(tables[i].slots, 0, TRANSFORM_SLOTS * sizeof(TransformSlot));
        part_maps[i].generation = tables[i].generation = 1;
        part_maps[i].count = tables[i].count = 0;
        memset(pass_views[i], 0, MAX_PASSES * sizeof(PassView));
    }
    if (!candidates) candidates = calloc(MAX_MOVES, sizeof(Candidate));
    if (!moves) moves = calloc(MAX_MOVES, sizeof(Move));
    if (!header_copy) header_copy = calloc(MAX_PASSES, SET_HEADER);
    if (!bucket_copies) bucket_copies = calloc(MAX_BUCKETS, sizeof(BucketCopy));
    if (!node_copy) node_copy = calloc(MAX_NODES, sizeof(uint64_t));
    if (!candidates || !moves || !header_copy || !bucket_copies || !node_copy) return 0;
    config.frames_per_tick = frames_per_tick;
    config.ring = ring;
    if (!config.now) native_frames_set_timing(NULL, NULL);
    building_map = 0;
    current_table = 0;
    previous_passes = 0;
    memset(&handed, 0, sizeof(handed));
    atomic_store(&handed_sequence, 0);
    memset(&render, 0, sizeof(render));
    render.period_ns = TICK_NS;
    memset(&budget, 0, sizeof(budget));
    memset(&counters, 0, sizeof(counters));
    memset(&window_stats, 0, sizeof(window_stats));
    atomic_store(&interpolating, 0);
    atomic_store(&kicks_total, 0);
    atomic_store(&ticks_total, 0);
    return 1;
}

static uint32_t hash64(uint64_t v) {
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdull;
    v ^= v >> 33;
    return (uint32_t)v;
}

static void part_put(PartMap *map, uint64_t command, uint64_t part) {
    if (map->count >= PART_SLOTS / 2) return;
    for (uint32_t i = hash64(command) & (PART_SLOTS - 1);; i = (i + 1) & (PART_SLOTS - 1)) {
        PartSlot *slot = &map->slots[i];
        if (slot->generation != map->generation) {
            *slot = (PartSlot){command, part, map->generation};
            ++map->count;
            return;
        }
        if (slot->command == command) {
            slot->part = part;
            return;
        }
    }
}

static uint64_t part_find(const PartMap *map, uint64_t command) {
    for (uint32_t i = hash64(command) & (PART_SLOTS - 1);; i = (i + 1) & (PART_SLOTS - 1)) {
        const PartSlot *slot = &map->slots[i];
        if (slot->generation != map->generation) return 0;
        if (slot->command == command) return slot->part;
    }
}

static uint32_t transform_hash(uint64_t part, uint32_t pass) {
    return hash64(part ^ ((uint64_t)pass << 48) ^ pass);
}

static TransformSlot *transform_find(TransformTable *table, uint64_t part, uint32_t pass) {
    for (uint32_t i = transform_hash(part, pass) & (TRANSFORM_SLOTS - 1);; i = (i + 1) & (TRANSFORM_SLOTS - 1)) {
        TransformSlot *slot = &table->slots[i];
        if (slot->generation != table->generation) return NULL;
        if (slot->part == part && slot->pass == pass) return slot;
    }
}

static TransformSlot *transform_put(TransformTable *table, uint64_t part, uint32_t pass, const float screen[16]) {
    if (table->count >= TRANSFORM_SLOTS / 2) return NULL;
    for (uint32_t i = transform_hash(part, pass) & (TRANSFORM_SLOTS - 1);; i = (i + 1) & (TRANSFORM_SLOTS - 1)) {
        TransformSlot *slot = &table->slots[i];
        if (slot->generation != table->generation) {
            slot->part = part;
            slot->pass = pass;
            slot->generation = table->generation;
            slot->ambiguous = 0;
            memcpy(slot->screen, screen, sizeof(slot->screen));
            ++table->count;
            return slot;
        }
        if (slot->part == part && slot->pass == pass) {
            slot->ambiguous = 1;
            return slot;
        }
    }
}

static uint64_t read64(uint64_t address) {
    uint64_t v;
    memcpy(&v, (const void *)(uintptr_t)address, sizeof(v));
    return v;
}

/* ---- main thread */

void GUEST_HOOK_ABI native_frames_part_hook(GuestRegs *regs) {
    if (regs->rbx && regs->r14) part_put(&part_maps[building_map], regs->rbx, regs->r14);
}

void GUEST_HOOK_ABI native_frames_kick_hook(GuestRegs *regs) {
    const uint64_t frame = regs->r14;
    FrameInfo info = {0};
    if (frame && regs->rsi == frame + FRAME_JOB) memcpy(&info.ticks, (const void *)(uintptr_t)(frame + FRAME_TICKS), 4);
    info.base = read64(config.ring + RING_BASE);
    uint32_t ring_size;
    memcpy(&ring_size, (const void *)(uintptr_t)(config.ring + RING_SIZE), 4);
    info.size = ring_size;
    info.end = read64(config.ring + RING_HEAD);
    info.start = read64(config.ring + RING_FRAME_START);
    info.kick_ns = now_ns();
    info.sequence = atomic_load_explicit(&handed_sequence, memory_order_relaxed) + 1;
    info.ticks = info.ticks > 0 ? info.ticks : 1;
    info.map = building_map;
    handed = info;
    building_map ^= 1;
    PartMap *next = &part_maps[building_map];
    if (++next->generation == 0) {
        memset(next->slots, 0, PART_SLOTS * sizeof(PartSlot));
        next->generation = 1;
    }
    next->count = 0;
    atomic_fetch_add_explicit(&kicks_total, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&ticks_total, (unsigned long long)info.ticks, memory_order_relaxed);
    atomic_store_explicit(&handed_sequence, info.sequence, memory_order_release);
}

/* ---- render thread */

static int ring_holds(const FrameInfo *info, uint64_t address, uint64_t length) {
    if (!info->base || !info->size || address < info->base || address + length > info->base + info->size) return 0;
    if (info->start <= info->end) return address >= info->start && address + length <= info->end;
    return address + length <= info->end || address >= info->start;
}

static int ring_valid(const FrameInfo *info) {
    const uint64_t top = info->base + info->size;
    return info->base && info->size && info->start >= info->base && info->start <= top && info->end >= info->base &&
           info->end <= top;
}

typedef struct {
    uint64_t begin;
    size_t count;
} Passes;

static Passes job_passes(uint64_t job) {
    Passes passes = {0, 0};
    if (!job) return passes;
    const uint64_t begin = read64(job + JOB_PASSES), end = read64(job + JOB_PASSES + 8);
    if (!begin || end < begin || (end - begin) % PASS_SIZE || (end - begin) / PASS_SIZE > MAX_PASSES) return passes;
    passes.begin = begin;
    passes.count = (size_t)((end - begin) / PASS_SIZE);
    return passes;
}

static uint64_t drawn_set(uint64_t pass) {
    const uint8_t index = *(const uint8_t *)(uintptr_t)(pass + PASS_SET_INDEX);
    return pass + PASS_SETS + (uint64_t)((index + 2) % 3) * SET_SIZE;
}

typedef struct {
    uint64_t begin;
    size_t count;
} Buckets;

static Buckets set_buckets(uint64_t set) {
    Buckets buckets = {0, 0};
    const uint64_t begin = read64(set + SET_BUCKETS), end = read64(set + SET_BUCKETS + 8);
    if (!begin || end < begin || (end - begin) % BUCKET_SIZE) return buckets;
    buckets.begin = begin;
    buckets.count = (size_t)((end - begin) / BUCKET_SIZE);
    return buckets;
}

static int bucket_nodes(uint64_t bucket, uint64_t *begin, size_t *count) {
    *begin = read64(bucket + BUCKET_BEGIN);
    const uint64_t end = read64(bucket + BUCKET_END);
    if (end == *begin) {
        *count = 0;
        return 1;
    }
    if (!*begin || end < *begin || (end - *begin) % 8) return 0;
    *count = (size_t)((end - *begin) / 8);
    return 1;
}

/* This tick's screen transforms of the queued parts, and the parts that moved little since the previous tick. */
static void capture(Passes passes, const FrameInfo *info, const PartMap *map) {
    TransformTable *current = &tables[current_table], *previous = &tables[current_table ^ 1];
    if (++current->generation == 0) {
        memset(current->slots, 0, TRANSFORM_SLOTS * sizeof(TransformSlot));
        current->generation = 1;
    }
    current->count = 0;
    PassView *views = pass_views[current_table], *before = pass_views[current_table ^ 1];
    size_t candidate_count = 0;
    move_count = 0;
    const int ring_ok = ring_valid(info);
    for (size_t p = 0; p < passes.count; ++p) {
        const uint64_t set = drawn_set(passes.begin + p * PASS_SIZE);
        PassView *view = &views[p];
        memcpy(view->view_projection, (const void *)(uintptr_t)(set + SET_VIEW_PROJECTION), sizeof(view->view_projection));
        view->valid = 1;
        view->invertible = (uint8_t)native_frames_invert_affine(view->view_projection, view->inverse);
        view->cut = !(previous_passes > (int)p && before[p].valid) ||
                    native_frames_camera_cut(before[p].view_projection, view->view_projection);
        if (!ring_ok) continue;
        const Buckets buckets = set_buckets(set);
        for (size_t b = 0; b < buckets.count; ++b) {
            uint64_t nodes;
            size_t count;
            if (!bucket_nodes(buckets.begin + b * BUCKET_SIZE, &nodes, &count)) continue;
            for (size_t n = 0; n < count; ++n) {
                const uint64_t node = read64(nodes + n * 8);
                if (!ring_holds(info, node, NODE_MATRIX_END)) continue;
                const uint64_t part = part_find(map, node);
                if (!part) continue;
                float model[16], screen[16];
                memcpy(model, (const void *)(uintptr_t)(node + NODE_MATRIX), sizeof(model));
                native_frames_multiply(model, view->view_projection, screen);
                if (!transform_put(current, part, (uint32_t)p, screen)) continue;
                if (candidate_count < MAX_MOVES) candidates[candidate_count++] = (Candidate){node, part, (uint32_t)p};
            }
        }
    }
    for (size_t p = passes.count; p < (size_t)MAX_PASSES && p < (size_t)previous_passes; ++p) views[p].valid = 0;
    uint64_t cut_passes = 0;
    for (size_t p = 0; p < passes.count; ++p) cut_passes += views[p].cut && previous_passes > (int)p && before[p].valid;
    counters.camera_cuts += cut_passes;
    for (size_t i = 0; i < candidate_count; ++i) {
        const Candidate *c = &candidates[i];
        const TransformSlot *now_slot = transform_find(current, c->part, c->pass);
        const TransformSlot *then_slot = render.have_previous ? transform_find(previous, c->part, c->pass) : NULL;
        const PassView *view = &views[c->pass];
        if (!now_slot || now_slot->ambiguous || !then_slot || then_slot->ambiguous || !view->invertible || view->cut) {
            ++counters.parts_held;
            continue;
        }
        if (!native_frames_similar(then_slot->screen, now_slot->screen)) {
            ++counters.parts_rejected;
            continue;
        }
        Move *move = &moves[move_count++];
        move->node = c->candidate_node;
        move->pass = c->pass;
        memcpy(move->previous, then_slot->screen, sizeof(move->previous));
        memcpy(move->current, now_slot->screen, sizeof(move->current));
    }
    previous_passes = (int)passes.count;
}

static void commit_previous(void) {
    current_table ^= 1;
    render.have_previous = 1;
}

/* Copies of what drawing a frame may change: the tick's per-frame ring data, the drawn sets' headers and the order of
 * their draw lists. */
static int snapshot(Passes passes, const FrameInfo *info) {
    if (!ring_valid(info)) return 0;
    uint64_t pieces[2][2] = {{0, 0}, {0, 0}}, total;
    if (info->start <= info->end) {
        pieces[0][0] = info->start, pieces[0][1] = info->end;
    } else {
        pieces[0][0] = info->start, pieces[0][1] = info->base + info->size;
        pieces[1][0] = info->base, pieces[1][1] = info->end;
    }
    total = (pieces[0][1] - pieces[0][0]) + (pieces[1][1] - pieces[1][0]);
    if (total > MAX_RING_COPY) return 0;
    if (total > ring_copy_capacity) {
        uint8_t *grown = realloc(ring_copy, total);
        if (!grown) return 0;
        ring_copy = grown;
        ring_copy_capacity = total;
    }
    header_count = bucket_count = node_count = 0;
    for (size_t p = 0; p < passes.count; ++p) {
        const uint64_t set = drawn_set(passes.begin + p * PASS_SIZE);
        header_sets[header_count] = set;
        memcpy(header_copy + header_count * SET_HEADER, (const void *)(uintptr_t)set, SET_HEADER);
        ++header_count;
        const Buckets buckets = set_buckets(set);
        for (size_t b = 0; b < buckets.count; ++b) {
            uint64_t nodes;
            size_t count;
            const uint64_t bucket = buckets.begin + b * BUCKET_SIZE;
            if (!bucket_nodes(bucket, &nodes, &count)) return 0;
            if (bucket_count >= MAX_BUCKETS || node_count + count > MAX_NODES) return 0;
            bucket_copies[bucket_count++] = (BucketCopy){bucket, nodes, nodes + count * 8, node_count};
            if (count) memcpy(node_copy + node_count, (const void *)(uintptr_t)nodes, count * 8);
            node_count += count;
        }
    }
    uint64_t at = 0;
    for (int i = 0; i < 2; ++i) {
        const uint64_t length = pieces[i][1] - pieces[i][0];
        if (length) memcpy(ring_copy + at, (const void *)(uintptr_t)pieces[i][0], length);
        ring_pieces[i][0] = pieces[i][0];
        ring_pieces[i][1] = pieces[i][1];
        at += length;
    }
    return 1;
}

/* Writes back only the blocks a frame changed: the video core tracks guest writes per page, and rewriting unchanged
 * pages of the ring would make it upload them again. */
static void restore_changed(uint8_t *to, const uint8_t *from, uint64_t length) {
    enum { BLOCK = 256 };
    for (uint64_t at = 0; at < length; at += BLOCK) {
        const uint64_t n = length - at < BLOCK ? length - at : BLOCK;
        if (memcmp(to + at, from + at, n)) memcpy(to + at, from + at, n);
    }
}

static void restore(void) {
    uint64_t at = 0;
    for (int i = 0; i < 2; ++i) {
        const uint64_t length = ring_pieces[i][1] - ring_pieces[i][0];
        if (length) restore_changed((uint8_t *)(uintptr_t)ring_pieces[i][0], ring_copy + at, length);
        at += length;
    }
    for (size_t i = 0; i < header_count; ++i)
        restore_changed((uint8_t *)(uintptr_t)header_sets[i], header_copy + i * SET_HEADER, SET_HEADER);
    for (size_t i = 0; i < bucket_count; ++i) {
        const BucketCopy *copy = &bucket_copies[i];
        memcpy((void *)(uintptr_t)(copy->bucket + BUCKET_BEGIN), &copy->begin, 8);
        memcpy((void *)(uintptr_t)(copy->bucket + BUCKET_END), &copy->end, 8);
        if (copy->end > copy->begin)
            restore_changed((uint8_t *)(uintptr_t)copy->begin, (const uint8_t *)(node_copy + copy->copy_at),
                            copy->end - copy->begin);
    }
}

static void apply(float alpha) {
    const PassView *views = pass_views[current_table];
    for (size_t i = 0; i < move_count; ++i) {
        const Move *move = &moves[i];
        float model[16];
        native_frames_interpolate(move->previous, move->current, views[move->pass].inverse, alpha, model);
        memcpy((void *)(uintptr_t)(move->node + NODE_MATRIX), model, sizeof(model));
    }
    counters.parts_moved += move_count;
}

static int frames_target(void) {
    const int allowed = dcpgpu_native_frames_allowed();
    if (allowed >= config.frames_per_tick) return config.frames_per_tick;
    return allowed < 1 ? 1 : allowed;
}

static void budget_reset(int target, int vsync) {
    budget.target = budget.cap = target;
    budget.vsync = vsync;
    budget.retry = RETRY_TICKS;
    budget.hold = budget.probe = 0;
}

static void budget_advance(void) {
    if (budget.probe && --budget.probe == 0) budget.retry = budget.retry / 2 > RETRY_TICKS ? budget.retry / 2 : RETRY_TICKS;
    if (budget.cap >= budget.target || !budget.hold || --budget.hold) return;
    ++budget.cap;
    ++counters.step_ups;
    budget.probe = PROBE_TICKS;
    budget.hold = budget.cap < budget.target ? budget.retry : 0;
}

static void budget_late(int frames) {
    if (frames < 2) return;
    if (budget.probe && budget.retry < RETRY_TICKS_MAX) budget.retry *= 2;
    budget.probe = 0;
    budget.cap = frames - 1;
    budget.hold = budget.retry;
    ++counters.step_downs;
}

static int frames_wanted(void) {
    const int target = frames_target(), vsync = dcpgpu_vsync_enabled();
    if (target != budget.target || vsync != budget.vsync) budget_reset(target, vsync);
    if (target < 2) return 1;
    budget_advance();
    const int frames = native_frames_fit(budget.cap, render.period_ns, render.render_ns);
    if (frames < target) {
        ++counters.fallback_budget;
        if (frames < budget.cap)
            ++counters.fallback_fit;
        else
            ++counters.fallback_cap;
    }
    return frames;
}

static void start_tick(uint64_t job, uint64_t now) {
    render.active = 1;
    render.index = 0;
    render.longest_ns = 0.0;
    const unsigned long long sequence = atomic_load_explicit(&handed_sequence, memory_order_acquire);
    const FrameInfo info = handed;
    const int fresh = sequence != render.sequence;
    render.sequence = sequence;
    if (fresh && info.kick_ns && render.last_kick && info.kick_ns > render.last_kick) {
        const double interval = (double)(info.kick_ns - render.last_kick);
        if (interval > 0.75 * TICK_NS && interval < 1.25 * TICK_NS)
            render.period_ns = render.period_ns * 0.95 + interval * 0.05;
        if (interval > 3 * TICK_NS) render.have_previous = 0;
    }
    if (fresh && info.kick_ns) render.last_kick = info.kick_ns;
    render.tick_start = fresh && info.kick_ns && info.kick_ns <= now && now - info.kick_ns < (uint64_t)TICK_NS ? info.kick_ns
                                                                                                              : now;
    const Passes passes = job_passes(job);
    int frames = frames_wanted();
    capture(passes, &info, &part_maps[info.map & 1]);
    if (frames > 1 && (!fresh || !render.have_previous)) {
        frames = 1;
        ++counters.fallback_previous;
    }
    if (frames > 1 && !snapshot(passes, &info)) {
        frames = 1;
        ++counters.fallback_snapshot;
    }
    render.frames = frames;
    if (frames > 1) {
        apply(1.0f / (float)frames);
        atomic_store(&interpolating, 1);
    } else {
        atomic_store(&interpolating, 0);
        commit_previous();
    }
}

static int compare_doubles(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

_Static_assert(NATIVE_FRAMES_MAX == 4, "report() prints four drawn counters");

/* present_wait_ms comes from the Vulkan presenter only; the OpenGL and Direct3D 11 renderers leave it at 0. */
static void report(uint64_t now) {
    if (!window_stats.start) {
        window_stats.start = now;
        window_stats.at_start = counters;
        window_stats.kicks = atomic_load(&kicks_total);
        window_stats.ticks = atomic_load(&ticks_total);
        dcpgpu_present_counts(&window_stats.presents);
        return;
    }
    if (now - window_stats.start < STATS_WINDOW_NS) return;
    const double seconds = (double)(now - window_stats.start) / 1e9;
    const NativeFramesStats *a = &window_stats.at_start, *b = &counters;
    const uint64_t kicks = atomic_load(&kicks_total), ticks = atomic_load(&ticks_total);
    DcpPresentCounts presents;
    dcpgpu_present_counts(&presents);
    double sum = 0.0;
    const size_t samples = window_stats.sample_count;
    for (size_t i = 0; i < samples; ++i) sum += window_stats.samples[i];
    qsort(window_stats.samples, samples, sizeof(double), compare_doubles);
    const double p95 = samples ? window_stats.samples[samples * 95 / 100] : 0.0;
    const double worst = samples ? window_stats.samples[samples - 1] : 0.0;
    const double tick_hz = (double)(ticks - window_stats.ticks) / seconds;
    const double moved = (double)(b->parts_moved - a->parts_moved), frames = (double)(b->interpolated - a->interpolated);
#define DRAWN(n) (unsigned long long)(b->drawn[n] - a->drawn[n])
    printf("Native frames: simulation_hz=%.2f handed_hz=%.2f scene_render_fps=%.2f interpolated_fps=%.2f "
           "guest_flip_fps=%.2f present_fps=%.2f repeated_fps=%.2f frames_per_tick=%d/%d render_ms_avg=%.2f "
           "render_ms_p95=%.2f render_ms_max=%.2f late_ticks=%llu budget_fallbacks=%llu no_previous=%llu "
           "snapshot_fallbacks=%llu parts_moved_per_frame=%.0f parts_held=%llu parts_rejected=%llu camera_cuts=%llu "
           "tick_drift_ms=%+.2f\n",
           tick_hz, (double)(kicks - window_stats.kicks) / seconds, (double)(b->renders - a->renders) / seconds,
           frames / seconds, (double)(presents.flips - window_stats.presents.flips) / seconds,
           (double)(presents.shown - window_stats.presents.shown) / seconds,
           (double)(presents.repeats - window_stats.presents.repeats) / seconds, render.frames, config.frames_per_tick,
           samples ? sum / samples / 1e6 : 0.0, p95 / 1e6, worst / 1e6, (unsigned long long)(b->late - a->late),
           (unsigned long long)(b->fallback_budget - a->fallback_budget),
           (unsigned long long)(b->fallback_previous - a->fallback_previous),
           (unsigned long long)(b->fallback_snapshot - a->fallback_snapshot), frames > 0 ? moved / frames : 0.0,
           (unsigned long long)(b->parts_held - a->parts_held), (unsigned long long)(b->parts_rejected - a->parts_rejected),
           (unsigned long long)(b->camera_cuts - a->camera_cuts),
           seconds * 1e3 - (double)(ticks - window_stats.ticks) * (TICK_NS / 1e6));
    printf("Native frames budget: target=%d vsync=%s sustained=%d ticks_by_frames=%llu/%llu/%llu/%llu "
           "render_estimate_ms=%.2f tick_ms_max=%.2f tick_budget_ms=%.2f deadline_limited=%llu render_limited=%llu "
           "step_downs=%llu step_ups=%llu retry_s=%.0f present_wait_ms=%.1f\n",
           budget.target, budget.vsync ? "on" : "off", budget.cap, DRAWN(0), DRAWN(1), DRAWN(2), DRAWN(3),
           render.render_ns / 1e6, window_stats.tick_ns_max / 1e6, (render.period_ns - LATE_NS) / 1e6,
           (unsigned long long)(b->fallback_cap - a->fallback_cap), (unsigned long long)(b->fallback_fit - a->fallback_fit),
           (unsigned long long)(b->step_downs - a->step_downs), (unsigned long long)(b->step_ups - a->step_ups),
           budget.retry * TICK_NS / 1e9, (double)(presents.frame_wait_ns - window_stats.presents.frame_wait_ns) / 1e6);
#undef DRAWN
    fflush(stdout);
    ++counters.reports;
    window_stats.start = now;
    window_stats.at_start = counters;
    window_stats.kicks = kicks;
    window_stats.ticks = ticks;
    window_stats.presents = presents;
    window_stats.sample_count = 0;
    window_stats.tick_ns_max = 0.0;
}

void GUEST_HOOK_ABI native_frames_begin_hook(GuestRegs *regs) {
    const uint64_t now = now_ns();
    if (!render.active) {
        start_tick(regs->rbx, now);
    } else {
        ++render.index;
        restore();
        if (render.index < render.frames - 1) {
            apply((float)(render.index + 1) / (float)render.frames);
        } else {
            atomic_store(&interpolating, 0);
            commit_previous();
        }
    }
    ++counters.renders;
    counters.interpolated += (uint64_t)atomic_load(&interpolating);
    render.frame_start = now;
}

void GUEST_HOOK_ABI native_frames_clear_hook(GuestRegs *regs) {
    if (!render.active) return;
    const uint64_t now = now_ns();
    const double took = (double)(now - render.frame_start);
    counters.render_ns += (uint64_t)took;
    /* An isolated frame longer than the tick only nudges the estimate; consecutive ones, or slow frames, set it. */
    const int stall = took >= render.period_ns - LATE_NS;
    const int isolated = stall && !render.stalled && render.render_ns > 0.0 && render.render_ns < render.period_ns - LATE_NS;
    render.stalled = stall;
    render.render_ns = took > render.render_ns && !isolated ? took : render.render_ns * 0.97 + took * 0.03;
    if (took > render.longest_ns) render.longest_ns = took;
    if (window_stats.sample_count < MAX_RENDER_SAMPLES) window_stats.samples[window_stats.sample_count++] = took;
    if (render.index < render.frames - 1) {
        regs->skip = 1;
        return;
    }
    render.active = 0;
    const double tick_ns = (double)(now - render.tick_start);
    if (tick_ns > window_stats.tick_ns_max) window_stats.tick_ns_max = tick_ns;
    ++counters.drawn[render.frames - 1];
    if (tick_ns > render.period_ns - LATE_NS) {
        ++counters.late;
        /* A frame that alone outlasts the tick is a stall fewer frames would not avoid; the draw time estimate covers it. */
        if (render.longest_ns < render.period_ns - LATE_NS) budget_late(render.frames);
    }
    report(now);
}

void GUEST_HOOK_ABI native_frames_wait_hook(GuestRegs *regs) {
    if (!render.active) return;
    const uint64_t slot = native_frames_slot_ns(render.tick_start, render.period_ns, render.index + 1, render.frames);
    const uint64_t now = now_ns();
    if (slot > now && slot - now < (uint64_t)render.period_ns) sleep_until(slot);
    regs->skip = 1;
}

void GUEST_HOOK_ABI native_frames_reset_hook(GuestRegs *regs) {
    if (atomic_load_explicit(&interpolating, memory_order_acquire)) regs->skip = 1;
}

void GUEST_HOOK_ABI native_frames_np_hook(GuestRegs *regs) {
    if (atomic_load_explicit(&interpolating, memory_order_acquire)) regs->skip = 1;
}

void native_frames_stats(NativeFramesStats *out) {
    *out = counters;
    out->kicks = atomic_load(&kicks_total);
    out->ticks = atomic_load(&ticks_total);
}

/* ---- install */

int native_frames_install(uint8_t *image, uint64_t size, uint64_t entry, const char *game, int frames_per_tick,
                          uint8_t *stubs, size_t stubs_size) {
    NativeFramesSites sites;
    char failure[192] = "";
    if (frames_per_tick < 2) return 0;
    if (!native_frames_locate(image, size, game, &sites, failure, sizeof(failure))) {
        printf("Native frames: unavailable for %s: %s; frames above 60 FPS are repeated\n",
               game ? game : "an unknown game build", failure);
        return 0;
    }
    if (frames_per_tick > NATIVE_FRAMES_MAX) frames_per_tick = NATIVE_FRAMES_MAX;
    if (!native_frames_prepare(frames_per_tick, (uint64_t)(uintptr_t)image + sites.ring)) {
        printf("Native frames: unavailable for %s: out of memory\n", game);
        return 0;
    }
    GuestHook hooks[NATIVE_FRAMES_HOOKS] = {
        {"native frames part", sites.part_queue, PART_HOOK_LENGTH, {0}, native_frames_part_hook},
        {"native frames kick", sites.kick_call, 5, {0}, native_frames_kick_hook},
        {"native frames clear", sites.clear_call, 5, {0}, native_frames_clear_hook},
        {"native frames wait", sites.wait_call, 5, {0}, native_frames_wait_hook},
        {"native frames begin", sites.begin_call, 5, {0}, native_frames_begin_hook},
        {"native frames reset", sites.reset_call, 5, {0}, native_frames_reset_hook},
        {"native frames np", sites.np_call, 5, {0}, native_frames_np_hook},
    };
    for (size_t i = 0; i < NATIVE_FRAMES_HOOKS; ++i) memcpy(hooks[i].original, image + hooks[i].offset, hooks[i].length);
    size_t bad = 0;
    const GuestHookStatus status =
        guest_hooks_install(image, size, entry, NULL, hooks, NATIVE_FRAMES_HOOKS, stubs, stubs_size, &bad);
    if (status != GUEST_HOOK_OK) {
        printf("Native frames: unavailable for %s: %s: %s\n", game, hooks[bad].name, guest_hook_status_text(status));
        return 0;
    }
    printf("Native frames: on (%s), %d frames per simulation tick\n", game, frames_per_tick);
    return 1;
}
