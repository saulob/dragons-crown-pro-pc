#include "pass_points.h"

#include <math.h>
#include <string.h>

#include "ultrawide_hooks.h"

enum {
    PASS_SIZE = 0xb30,
    PASS_WINDOW = 0x180,
    PASS_FORWARD = 0x200, /* to window pixels */
    PASS_INVERSE = 0x240,
    PLAYFIELD_PASS = 0x10,
    POINTER_PASS = 0x28,
    PIXEL_PASS = 0x29, /* the target's own pixels: the commit leaves it alone */
    FRAME_WORDS = (sizeof(PassPointsFrame) + 3) / 4,
};

typedef struct {
    float x, y;
} Point;

static Point through(const uint8_t *matrix, Point p) {
    float m[16];
    memcpy(m, matrix, sizeof(m));
    const Point out = {p.x * m[0] + p.y * m[4] + m[12], p.x * m[1] + p.y * m[5] + m[13]};
    return out;
}

/* The game keeps its own view in these: the world and the pointer's pass. */
static int native_pass(uint32_t id) {
    return id == POINTER_PASS || ultrawide_is_world_pass(id);
}

/* The presented camera on a world layer's window points: w' = (w + shift - centre) * scale + centre. */
typedef struct {
    float shift_x, shift_y, centre_x, centre_y, scale;
} LayerMove;

static LayerMove layer_move(const PassPointsFrame *frame, uint32_t id) {
    LayerMove move = {0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    const uint32_t layer = id == POINTER_PASS ? PLAYFIELD_PASS : id;
    if (!(frame->parallax_known >> layer & 1) || advanced_camera_transform_identity(&frame->transform) ||
        !(frame->transform.scale > 0.0f))
        return move;
    const uint8_t *pass = frame->passes + (size_t)layer * PASS_SIZE;
    float forward[16], window[16];
    memcpy(forward, pass + PASS_FORWARD, sizeof(forward));
    memcpy(window, pass + PASS_WINDOW, sizeof(window));
    const float tx = -frame->transform.offset.x * frame->parallax[layer][0];
    const float ty = -frame->transform.offset.y * frame->parallax[layer][1];
    move.shift_x = tx * forward[0] + ty * forward[4];
    move.shift_y = tx * forward[1] + ty * forward[5];
    move.centre_x = window[12];
    move.centre_y = window[13];
    move.scale = frame->transform.scale;
    return move;
}

int pass_points_convert(const PassPointsFrame *frame, uint32_t dst, uint32_t src, const float in[2], float out[2]) {
    if (!frame || !frame->passes || dst >= ADVANCED_CAMERA_PASSES || src >= ADVANCED_CAMERA_PASSES) return 0;
    const int from_native = native_pass(src), to_native = native_pass(dst);
    const int from_pixels = src == PIXEL_PASS, to_pixels = dst == PIXEL_PASS;
    if (from_native == to_native && from_pixels == to_pixels) return 0;
    const float growth = frame->growth > 1.0f ? frame->growth : 1.0f;
    if (growth == 1.0f && advanced_camera_transform_identity(&frame->transform)) return 0;

    const uint8_t *from = frame->passes + (size_t)src * PASS_SIZE, *to = frame->passes + (size_t)dst * PASS_SIZE;
    float window[16];
    memcpy(window, to + PASS_WINDOW, sizeof(window));
    const float centre_y = window[13];
    const Point start = {in[0], in[1]};
    Point w = through(from + PASS_FORWARD, start);
    if (from_native) {
        const LayerMove move = layer_move(frame, src);
        w.x = (w.x + move.shift_x - move.centre_x) * move.scale + move.centre_x;
        w.y = (w.y + move.shift_y - move.centre_y) * move.scale + move.centre_y;
    }
    if (from_pixels) {
        w.y = (w.y - centre_y) * growth + centre_y;
        const float half = fabsf(window[5]);
        if (frame->framed && half > 0.0f) w.y = fminf(fmaxf(w.y, centre_y - half), centre_y + half);
    } else if (to_pixels) {
        w.y = (w.y - centre_y) / growth + centre_y;
    }
    if (to_native) {
        const LayerMove move = layer_move(frame, dst);
        w.x = (w.x - move.centre_x) / move.scale + move.centre_x - move.shift_x;
        w.y = (w.y - move.centre_y) / move.scale + move.centre_y - move.shift_y;
    }
    const Point end = through(to + PASS_INVERSE, w);
    if (!isfinite(end.x) || !isfinite(end.y)) return 0;
    out[0] = end.x;
    out[1] = end.y;
    return 1;
}

/* The game converts points on several threads: a sequence-checked copy. */
static struct {
    int active;
    unsigned sequence;
    uint32_t words[FRAME_WORDS];
} g_published;

void pass_points_publish(const PassPointsFrame *frame) {
    const int active = frame && frame->passes &&
                       (frame->growth > 1.0f || !advanced_camera_transform_identity(&frame->transform));
    if (!active) {
        __atomic_store_n(&g_published.active, 0, __ATOMIC_RELEASE);
        return;
    }
    uint32_t words[FRAME_WORDS] = {0};
    memcpy(words, frame, sizeof(*frame));
    __atomic_add_fetch(&g_published.sequence, 1, __ATOMIC_ACQ_REL);
    for (size_t i = 0; i < FRAME_WORDS; ++i) __atomic_store_n(&g_published.words[i], words[i], __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_published.sequence, 1, __ATOMIC_ACQ_REL);
    __atomic_store_n(&g_published.active, 1, __ATOMIC_RELEASE);
}

static int published(PassPointsFrame *frame) {
    for (int attempt = 0; attempt < 4; ++attempt) {
        const unsigned before = __atomic_load_n(&g_published.sequence, __ATOMIC_ACQUIRE);
        if (before & 1u) continue;
        uint32_t words[FRAME_WORDS];
        for (size_t i = 0; i < FRAME_WORDS; ++i) words[i] = __atomic_load_n(&g_published.words[i], __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&g_published.sequence, __ATOMIC_RELAXED) != before) continue;
        memcpy(frame, words, sizeof(*frame));
        return 1;
    }
    return 0;
}

void GUEST_HOOK_ABI pass_points_hook(GuestRegs *regs) {
    if (!__atomic_load_n(&g_published.active, __ATOMIC_ACQUIRE)) return;
    const uint32_t dst = (uint32_t)regs->rsi, src = (uint32_t)regs->rdx;
    if (dst >= ADVANCED_CAMERA_PASSES || src >= ADVANCED_CAMERA_PASSES || !regs->rcx || !regs->rdi) return;
    if (native_pass(dst) == native_pass(src) && (dst == PIXEL_PASS) == (src == PIXEL_PASS)) return;
    PassPointsFrame frame;
    float in[2], out[2];
    memcpy(in, (const void *)(uintptr_t)regs->rcx, sizeof(in));
    if (!published(&frame) || !pass_points_convert(&frame, dst, src, in, out)) return;
    memcpy((void *)(uintptr_t)regs->rdi, out, sizeof(out));
    regs->rax = regs->rdi;
    regs->skip = 1;
}

/* push rbp; mov rbp,rsp; push r15 (replaced), then push r14; push rbx; push rax; vmovss xmm0,[rcx] */
static const uint8_t kFunction[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0xc5, 0xfa, 0x10, 0x01};
enum { REPLACED = 6 };

uint32_t pass_points_locate(const uint8_t *image, uint64_t size, uint32_t pointer_site) {
    if (!image || pointer_site < 5 || pointer_site > size || image[pointer_site - 5] != 0xe8) return 0;
    int32_t rel;
    memcpy(&rel, image + pointer_site - 4, sizeof(rel));
    const int64_t function = (int64_t)pointer_site + rel;
    if (function <= 0 || (uint64_t)function + sizeof(kFunction) > size) return 0;
    return memcmp(image + function, kFunction, sizeof(kFunction)) ? 0 : (uint32_t)function;
}

size_t pass_points_stub_bytes(void) {
    return guest_hook_stub_size();
}

int pass_points_install(uint8_t *image, uint64_t size, uint64_t entry, uint32_t function, uint8_t *stubs, size_t stubs_size) {
    if (!image || !function || !stubs || stubs_size < pass_points_stub_bytes()) return 0;
    GuestHook hook;
    memset(&hook, 0, sizeof(hook));
    hook.name = "pass points";
    hook.offset = function;
    hook.length = REPLACED;
    memcpy(hook.original, kFunction, REPLACED);
    hook.handler = pass_points_hook;
    const GuestImageId id = {size, entry};
    size_t bad = 0;
    return guest_hooks_install(image, size, entry, &id, &hook, 1, stubs, stubs_size, &bad) == GUEST_HOOK_OK;
}
