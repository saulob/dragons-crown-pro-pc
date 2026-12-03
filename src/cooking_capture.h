/* DEBUG_SAULO: observational Cooking Camp capture for the debug camp sessions (US 1.00). Writes a JSON Lines file next
 * to the game log; reads game memory only, never writes it. docs/AI_COOKING.md documents the event schema. */
#ifndef DCP_COOKING_CAPTURE_H
#define DCP_COOKING_CAPTURE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COOKING_CAPTURE_VERSION 2
enum { COOKING_CAPTURE_SEATS = 4, COOKING_CAPTURE_OBJECTS = 64, COOKING_CAPTURE_BUTTONS = 24, COOKING_CAPTURE_AXES = 4 };

typedef struct {
    int kind; /* AiCookSeatKind: 0 empty, 1 human, 2 CPU, 3 remote */
    int klass;
    uint64_t participant; /* the native seat record */
    uint64_t cursor, controller;
    int active;
    float screen_x, screen_y, velocity_x, velocity_y;
    float world_x, world_y; /* cursor +0x38fc */
    float unit_x, unit_y;   /* cursor +0x3f0, the point the native touch test uses */
    int touch_state, touch_mode, press_latch, tapped;
    uint64_t held_iface; /* cursor +0x3910: the last held object's interface (object +0x3e8) */
    int held_object;     /* index into objects whose +0x3e8 is held_iface, -1 */
    int held_unit;       /* the unit carried now (food state 0, carrier state 5), -1 */
    int hover_unit;      /* camp manager's hovered unit word of the seat, -1 */
    int pad_valid;
    uint32_t buttons_held; /* raw button i held, from the seat's pad */
    uint32_t actions_held;   /* bit 0: action 0x01, bit 1: 0x29, bit 2: 0x2a (the camp confirm), from raw buttons */
    uint32_t actions_source; /* the same bits for actions a device source drives (their state is not read) */
    float axes[COOKING_CAPTURE_AXES]; /* native device axes 2..5 */
    /* CPU seats driven by AI Companion Cooking. */
    int driven, profile, expected_unit;
    const char *step, *action, *phase;
    unsigned action_corr;
    float requested_x, requested_y;
    int requested_button;
    float consumed_x, consumed_y; /* the stick values the game's axis reader received */
    unsigned axis_reads, pad_lookups;
    int confirm_button; /* the virtual pad's raw confirm button, -1 */
} CookingCaptureSeat;

typedef struct {
    uint64_t address;
    int unit; /* native unit id, -1 */
    int subtype, item, state, step;
    float x, y, z, hit_x, hit_y, hit_z;
    float touch_x, touch_y; /* (x + hit_x, y + hit_y + z + hit_z), the native touch test's point */
    int linked_unit;        /* +0x38c0 word, -1 for 0xffff */
    int level;              /* +0x38c2 */
    int frames;             /* +0x38c4 */
    int placer;             /* cookware +0x4cb0, -1 elsewhere */
    int bites, dishes;      /* plate +0x3bb8, +0x3bc0, -1 elsewhere */
    int target_unit;        /* food +0x3bb8 word, -1 elsewhere */
    float quality;          /* food +0x3bbc */
    float control[2][4];    /* station: stir and remove controls (min x, min y, max x, max y), cursor space */
} CookingCaptureObject;

typedef struct {
    uint32_t frame;
    int frames_left, paused, phase, state, tutorial_step, window_open;
    int score_total;
    CookingCaptureSeat seats[COOKING_CAPTURE_SEATS];
    CookingCaptureObject objects[COOKING_CAPTURE_OBJECTS];
    int object_count;
} CookingCaptureFrame;

typedef struct {
    unsigned session;
    const char *build, *camp;
    int solo; /* Ctrl+F3: one human, no AI input */
    int tutorial_kept;
    int ai_setting;
    float screen_width, screen_height; /* the game's own screen space the cursor is clamped to */
    uint32_t seed;
    int seed_overridden;
} CookingCaptureStart;

/* The image whose class vtables identify messages, and the game log the capture file is named after. */
void cooking_capture_configure(const uint8_t *image, uint64_t image_size, const char *log_path);
/* The capture file name for a session: <log without .log>_cooking_capture[_N].jsonl; 0 when it does not fit. */
int cooking_capture_file_name(const char *log_path, unsigned session, char *out, size_t size);
int cooking_capture_begin(const CookingCaptureStart *start);
void cooking_capture_end(const char *why);
int cooking_capture_active(void);
const char *cooking_capture_path(void);
void cooking_capture_frame(const CookingCaptureFrame *frame);
/* A camp message at a hooked receiver: `site` names the hook, `receiver` the object or interface that got it. */
void cooking_capture_message(const char *site, uint64_t receiver, uint64_t message);
/* Receives every decoded CAMPCMD (sender seat, sub-command, mode, target unit) even while no capture file is open. */
void cooking_capture_set_campcmd_observer(void (*observer)(int seat, int sub, int mode, int target));
/* An event with ready JSON fields (no braces), e.g. "\"amount\":100". */
void cooking_capture_event(const char *name, int seat, const char *fields);
/* An AI Companion Cooking event: `event` is its name, `fields` ready JSON. */
void cooking_capture_ai_event(int seat, const char *event, const char *fields);

typedef struct {
    uint64_t events, dropped, write_failures, bytes;
} CookingCaptureStats;
CookingCaptureStats cooking_capture_stats(void);

#ifdef __cplusplus
}
#endif

#endif
