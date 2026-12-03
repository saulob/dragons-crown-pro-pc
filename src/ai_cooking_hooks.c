/* AI Companion Cooking on the game: the camp snapshot, the per-seat virtual pads and the gates that let an AI seat's
 * native cursor take them. Only the build table below knows addresses and layouts. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ai_cooking.h"
#include "cooking_capture.h"

#define LOG "DEBUG_SAULO AI Cooking: "
#define SEED_ENV "DCP_DEBUG_SAULO_AI_COOKING_SEED"

typedef struct {
    uint32_t offset;
    uint8_t length;
    uint8_t original[GUEST_HOOK_MAX_LENGTH];
} Site;

/* Where the camp keeps what the AI reads, relative to the objects named. */
typedef struct {
    uint32_t manager_owner, owner_units, units_game, game_party, game_ui, ui_timer, ui_window;
    uint32_t timer_frames, timer_paused, manager_state, manager_phase;
    int cooking_phase;
    uint32_t seat_base, seat_size, seat_kind, seat_flags, seat_pad;
    uint32_t units_cursors, cursor_stride, cursor_controller, cursor_active, cursor_x, cursor_y, cursor_world_x, cursor_world_y,
        cursor_held, held_offset, controller_screen_x, controller_screen_y;
    uint32_t units_begin, units_end, unit_entry, unit_object;
    uint32_t object_category, object_subtype, object_state, object_x, object_y, object_z, object_item, hit_x, hit_y, hit_z,
        record_class;
    uint32_t food_first, food_count, params_base, params_stride, params_value, params_special, params_duration;
    uint32_t params_bonus[2], params_seasoning, owner_camp;
    uint32_t vessel_food, utensil_level, utensil_placer;
    uint32_t game_pads, pad_size, pad_modal, pad_actions, action_size, action_raw, action_flag, action_count, action_disabled,
        action_blocked, action_source, action_total, pad_buttons, button_size;
    uint32_t manager_tutorial, manager_hover_units, manager_score, object_step, object_ai, ai_unit, unit_id_getter;
    uint32_t controller_velocity_x, controller_velocity_y, controller_touch_state, controller_tapped, controller_press_latch,
        controller_touch_mode, cursor_unit_x, cursor_unit_y;
    uint32_t input_root, input_screen, screen_width, screen_height, input_devices, device_stride, device_axes, pad_slot,
        pad_axis_map;
    uint32_t vessel_counter_frames, plate_bites, plate_dishes, food_target, food_quality;
    uint32_t station_controls[2]; /* min x, min y, max x, max y of the stir and remove controls */
    int stir_level_limit;
    uint32_t class_bytes[5]; /* subtypes 0-3, 4-7, 8-11, 12-15, 16+ */
    int tutorial_done;
    int camp_category;
    int confirm_action;
} Layout;

typedef struct {
    const char *game;
    uint64_t image_bytes, entry;
    Site sites[AI_COOK_SITE_COUNT];
    Layout layout;
} Build;

#define PROLOGUE6 {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}

static const Build kBuilds[] = {
    {"CUSA10454-1.00",
     18841696,
     0x54c690,
     {
         {0x37ce60, 6, PROLOGUE6},
         {0x39b880, 6, PROLOGUE6},
         {0x43cf0, 7, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53}},
         {0x39ae86, 8, {0x8b, 0x09, 0x85, 0x88, 0xe4, 0x21, 0x00, 0x00}},
         {0x39b6df, 8, {0x8b, 0x00, 0x85, 0x81, 0xe4, 0x21, 0x00, 0x00}},
         {0x2b8c12, 5, {0xe8, 0x89, 0xe5, 0xd6, 0xff}},
         {0x2b8df6, 5, {0xe8, 0xa5, 0xe3, 0xd6, 0xff}},
         {0x2b8ee6, 5, {0xe8, 0xb5, 0xe2, 0xd6, 0xff}},
         {0x37e891, 5, {0xe8, 0x0a, 0x89, 0xca, 0xff}},
         {0x37e89d, 5, {0xe8, 0x1e, 0x89, 0xca, 0xff}},
         {0x3815a0, 6, PROLOGUE6},
         {0x389a50, 6, PROLOGUE6},
     },
     {
         .manager_owner = 0x1e0, .owner_units = 0x998, .units_game = 0x20, .game_party = 0x80, .game_ui = 0xa8,
         .ui_timer = 0x738, .ui_window = 0x238, .timer_frames = 0x610, .timer_paused = 0x614,
         .manager_state = 0x5b, .manager_phase = 0x5c, .cooking_phase = 0,
         .seat_base = 0xa8, .seat_size = 0x23b0, .seat_kind = 0x21e0, .seat_flags = 0x21e4, .seat_pad = 0x21dc,
         .units_cursors = 0x1a0, .cursor_stride = 0x20, .cursor_controller = 0x9b8, .cursor_active = 0x1bb,
         .cursor_x = 0x3f0, .cursor_y = 0x3f4, .cursor_world_x = 0x38fc, .cursor_world_y = 0x3900, .cursor_held = 0x3910,
         .held_offset = 0x3e8,
         .controller_screen_x = 0xabc, .controller_screen_y = 0xac0,
         .units_begin = 0xa0, .units_end = 0xa8, .unit_entry = 0x20, .unit_object = 8,
         .object_category = 0x2980, .object_subtype = 0x7b8, .object_state = 0x103, .object_x = 0x3f0,
         .object_y = 0x3f4, .object_z = 0x3f8, .object_item = 0x29c4, .hit_x = 0x2c00, .hit_y = 0x2c04, .hit_z = 0x2c08,
         .record_class = 0x27,
         .food_first = 113, .food_count = 40, .params_base = 0xbda4d0, .params_stride = 0x54, .params_value = 4,
         .params_special = 0x18, .params_duration = 0x30, .params_bonus = {0x08, 0x1c}, .params_seasoning = 0x40,
         .owner_camp = 0x4418,
         .vessel_food = 0x38c0, .utensil_level = 0x38c2, .utensil_placer = 0x4cb0,
         .game_pads = 0x110, .pad_size = 0x920, .pad_modal = 0x8dd, .pad_actions = 0xa0, .action_size = 0x30,
         .action_raw = 0, .action_flag = 0x14, .action_count = 0x15, .action_disabled = 0x11, .action_blocked = 0x13,
         .action_source = 0x28, .action_total = 0x2b, .pad_buttons = 0x28, .button_size = 5,
         .camp_category = 2,
         .confirm_action = 0x2a,
         .manager_tutorial = 0x5d, .manager_hover_units = 0xae0, .manager_score = 0xaec, .object_step = 0x104,
         .object_ai = 0x9b8, .ai_unit = 0x70, .unit_id_getter = 0xf8,
         .controller_velocity_x = 0xac4, .controller_velocity_y = 0xac8, .controller_touch_state = 0xae8,
         .controller_tapped = 0xb18, .controller_press_latch = 0xb1b, .controller_touch_mode = 0xb1c,
         .cursor_unit_x = 0x3f0, .cursor_unit_y = 0x3f4,
         .input_root = 0xe78708, .input_screen = 0x40, .screen_width = 0x3c, .screen_height = 0x40, .input_devices = 0x68,
         .device_stride = 0x1d0, .device_axes = 0x50, .pad_slot = 0xc, .pad_axis_map = 0x8b0,
         .vessel_counter_frames = 0x38c4, .plate_bites = 0x3bb8, .plate_dishes = 0x3bc0, .food_target = 0x3bb8,
         .food_quality = 0x3bbc,
         .station_controls = {0x3bbc, 0x3bd0},
         .stir_level_limit = 3,
         .class_bytes = {0x4190, 0x3bc0, 0x4cc0, 0x4190, 0x3bf0},
         .tutorial_done = 0x13,
     }},
};

enum { PAD_BYTES = 0x920, PAD_BUTTONS = 0x18, NO_BUTTON = 0x18, FRESH_MS = 150, STATUS_FRAMES = 300, FRAMES_PER_SECOND = 60 };

typedef struct {
    unsigned pad_lookups, virtual_pads, axis_reads, gate_passes, human_tests, presses;
    unsigned frame_axis_reads, frame_pad_lookups;
    float consumed_x, consumed_y;
    float last_x, last_y;
} SeatCounters;

typedef struct {
    uint64_t cursor, controller, held_iface;
    int held_object;
} SeatNative;

static const Build *build;
static int installed;
static void (*assist_observer)(void);

/* Game thread only (the camp manager frame and the hooks it reaches). */
static uint64_t camp_manager;
static uint64_t seat_records[AI_COOK_SEATS], controllers[AI_COOK_SEATS];
static unsigned driven;
static _Alignas(16) uint8_t pads[AI_COOK_SEATS][PAD_BYTES];
static int pads_ready, confirm_raw = -1;
static AiCookInput inputs[AI_COOK_SEATS], last_inputs[AI_COOK_SEATS];
static uint64_t last_frame_ms;
static int assist_reported, summary_printed, online_logged;
static unsigned manager_frames, driving_frames, unreadable_frames, session_count;
static int (*camp_source)(void), (*solo_source)(void), (*tutorial_source)(void);
static const uint8_t *image_base;
static uint64_t image_bytes;
static int solo_logged;
static int last_frames_left;
static uint32_t camp_seed;
static int camp_seed_overridden;
static SeatCounters counters[AI_COOK_SEATS];
static const uint32_t kZero = 0;
static AiCookWorld camp_world;
static int camp_world_ready;

int ai_cooking_available(void) {
    return installed;
}

void ai_cooking_set_assist_observer(void (*observer)(void)) {
    assist_observer = observer;
}

void ai_cooking_set_debug_session(int (*camp_variant)(void), int (*solo)(void), int (*tutorial_kept)(void)) {
    camp_source = camp_variant;
    solo_source = solo;
    tutorial_source = tutorial_kept;
}

static uint64_t u64_at(uint64_t a) {
    uint64_t v;
    memcpy(&v, (const void *)(uintptr_t)a, sizeof(v));
    return v;
}

static int32_t i32_at(uint64_t a) {
    int32_t v;
    memcpy(&v, (const void *)(uintptr_t)a, sizeof(v));
    return v;
}

static uint16_t u16_at(uint64_t a) {
    uint16_t v;
    memcpy(&v, (const void *)(uintptr_t)a, sizeof(v));
    return v;
}

static float f32_at(uint64_t a) {
    float v;
    memcpy(&v, (const void *)(uintptr_t)a, sizeof(v));
    return v;
}

static uint8_t u8_at(uint64_t a) {
    return *(const uint8_t *)(uintptr_t)a;
}

static uint64_t now_ms(void) {
    struct timespec t;
    return timespec_get(&t, TIME_UTC) ? (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u : 0;
}

/* The hooks act only for seats the last camp frame drove; a camp that stopped running drives none. */
static int driven_seat(int seat) {
    return seat >= 0 && (driven >> seat & 1u) && now_ms() - last_frame_ms < FRESH_MS;
}

static int seat_of_record(uint64_t record) {
    for (int seat = 0; record && seat < AI_COOK_SEATS; ++seat)
        if (seat_records[seat] == record) return driven_seat(seat) ? seat : -1;
    return -1;
}

static int seat_of_pad(uint64_t pad) {
    for (int seat = 0; pad && seat < AI_COOK_SEATS; ++seat)
        if (pad == (uint64_t)(uintptr_t)pads[seat]) return driven_seat(seat) ? seat : -1;
    return -1;
}

static int any_seat_of_controller(uint64_t controller) {
    for (int seat = 0; controller && seat < AI_COOK_SEATS; ++seat)
        if (controllers[seat] == controller) return seat;
    return -1;
}

static uint8_t *action_entry(uint8_t *pad, int action) {
    const Layout *l = &build->layout;
    return pad + l->pad_actions + (uint32_t)action * l->action_size;
}

static int action_raw(const uint8_t *entry, int r) {
    int32_t raw;
    memcpy(&raw, entry + build->layout.action_raw + 4u * (uint32_t)r, sizeof(raw));
    return raw;
}

/* An AI seat's cursor reads its own pad: a copy of the player's in which no action reads a device (the player's input
 * never reaches it) and the camp confirm (action 0x2a, which the cursor update tests) sits alone on one raw button. */
static int build_pads(uint64_t game, uint64_t player_record) {
    const Layout *l = &build->layout;
    const uint64_t pads_base = u64_at(game + l->game_pads);
    uint32_t pad = u8_at(player_record + l->seat_pad);
    if (!pads_base) return 0;
    if (pad > 3) pad = 0;
    uint8_t template_pad[PAD_BYTES];
    memcpy(template_pad, (const void *)(uintptr_t)(pads_base + pad * l->pad_size), PAD_BYTES);
    uint32_t used_raw = 0;
    for (int action = 0; action < (int)l->action_total; ++action) {
        uint8_t *entry = action_entry(template_pad, action);
        memset(entry + l->action_source, 0, sizeof(uint64_t));
        int count = entry[l->action_count];
        if (count > 4) count = 4;
        for (int r = 0; r < count; ++r) {
            const int raw = action_raw(entry, r);
            if (raw >= 0 && raw < PAD_BUTTONS) used_raw |= 1u << raw;
        }
    }
    confirm_raw = -1;
    for (int raw = PAD_BUTTONS - 1; raw >= 0 && confirm_raw < 0; --raw)
        if (!(used_raw >> raw & 1u)) confirm_raw = raw;
    if (confirm_raw < 0) {
        uint8_t *entry = action_entry(template_pad, l->confirm_action);
        confirm_raw = entry[l->action_count] ? action_raw(entry, 0) : -1;
        if (confirm_raw < 0 || confirm_raw >= PAD_BUTTONS) return 0;
    }
    uint8_t *confirm = action_entry(template_pad, l->confirm_action);
    const int32_t raw = confirm_raw;
    memcpy(confirm + l->action_raw, &raw, sizeof(raw));
    confirm[l->action_flag] = 0;
    confirm[l->action_count] = 1;
    confirm[l->action_disabled] = 0;
    confirm[l->action_blocked] = 0;
    template_pad[l->pad_modal] = 1;
    memset(template_pad + l->pad_buttons, 0, PAD_BUTTONS * l->button_size);
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) memcpy(pads[seat], template_pad, PAD_BYTES);
    printf(LOG "virtual pads built from pad %u: camp confirm (action 0x%x) on raw button %d, device sources cleared\n", pad,
           l->confirm_action, confirm_raw);
    return 1;
}

static void press_confirm(int seat, int press) {
    const Layout *l = &build->layout;
    if (confirm_raw < 0) return;
    const int was = last_inputs[seat].button;
    if (press && !was) ++counters[seat].presses;
    uint8_t *button = pads[seat] + l->pad_buttons + (uint32_t)confirm_raw * l->button_size;
    button[0] = (uint8_t)(press != 0);
    button[1] = (uint8_t)(press && !was);
    button[3] = 0;
    button[4] = (uint8_t)(!press && was);
}

static AiCookGroup group_of(int subtype, int *index) {
    if (subtype < 4) return *index = subtype, AI_COOK_STATION;
    if (subtype < 8) return *index = subtype - 4, AI_COOK_CARRIER;
    if (subtype < 0xc) return *index = subtype - 8, AI_COOK_COOKWARE;
    if (subtype < 0x10) return *index = subtype - 0xc, AI_COOK_PLATE;
    return *index = subtype - 0x10, AI_COOK_FOOD;
}

/* The unit id getter is a virtual call; only a plain field read (movzx from rdi) is followed, never called. */
static int unit_id_of(uint64_t object) {
    const Layout *l = &build->layout;
    if (!image_base) return -1;
    const uint64_t ai = u64_at(object + l->object_ai), unit = ai ? u64_at(ai + l->ai_unit) : 0;
    const uint64_t vtable = unit ? u64_at(unit) : 0, base = (uint64_t)(uintptr_t)image_base;
    if (!vtable || vtable < base || vtable + l->unit_id_getter + 8 > base + image_bytes) return -1;
    const uint64_t function = u64_at(vtable + l->unit_id_getter);
    if (function < base || function + 9 > base + image_bytes) return -1;
    const uint8_t *code = (const uint8_t *)(uintptr_t)function;
    uint32_t field;
    if (code[0] == 0x0f && code[1] == 0xb7 && code[2] == 0x47 && code[4] == 0xc3) field = code[3];
    else if (code[0] == 0x0f && code[1] == 0xb7 && code[2] == 0x87 && code[7] == 0xc3) memcpy(&field, code + 3, 4);
    else return -1;
    return field < 0x400 ? u16_at(unit + field) : -1;
}

static int linked_word(uint64_t at) {
    const int16_t v = (int16_t)u16_at(at);
    return v < 0 ? -1 : v;
}

static int control_ok(const float r[4]) {
    for (int i = 0; i < 4; ++i)
        if (!(fabsf(r[i]) < 4096.0f)) return 0;
    return r[0] < r[2] && r[1] < r[3];
}

static void read_controls(uint64_t station, AiCookObject *obj) {
    obj->controls_valid = 1;
    for (int c = 0; c < 2; ++c) {
        for (int i = 0; i < 4; ++i) obj->control[c][i] = f32_at(station + build->layout.station_controls[c] + 4u * (uint32_t)i);
        obj->controls_valid &= control_ok(obj->control[c]);
    }
}

static int in_control(const float r[4], float x, float y) {
    return x >= r[0] && x <= r[2] && y >= r[1] && y <= r[3];
}

static void read_objects(uint64_t units, AiCookWorld *w) {
    const Layout *l = &build->layout;
    const uint64_t begin = u64_at(units + l->units_begin), end = u64_at(units + l->units_end);
    if (!begin || end < begin || (end - begin) % l->unit_entry || (end - begin) / l->unit_entry > 4096) return;
    for (uint64_t e = begin; e < end && w->object_count < AI_COOK_MAX_OBJECTS; e += l->unit_entry) {
        const uint64_t o = u64_at(e + l->unit_object);
        if (!o || i32_at(o + l->object_category) != l->camp_category) continue;
        const int subtype = i32_at(o + l->object_subtype);
        if (subtype < 0 || subtype >= 0x10 + 64) continue;
        AiCookObject *obj = &w->objects[w->object_count++];
        memset(obj, 0, sizeof(*obj));
        obj->address = o;
        obj->subtype = subtype;
        obj->group = group_of(subtype, &obj->index);
        obj->unit = unit_id_of(o);
        obj->state = u8_at(o + l->object_state);
        obj->step = u8_at(o + l->object_step);
        obj->x = f32_at(o + l->object_x);
        obj->y = f32_at(o + l->object_y);
        obj->z = f32_at(o + l->object_z);
        obj->hit_x = f32_at(o + l->hit_x);
        obj->hit_y = f32_at(o + l->hit_y);
        obj->hit_z = f32_at(o + l->hit_z);
        /* 0x28c120 adds the hit offset to the position, 0x4a480 folds z into y, 0x7990 measures the cursor against it. */
        obj->touch_x = obj->x + obj->hit_x;
        obj->touch_y = obj->y + obj->hit_y + obj->z + obj->hit_z;
        obj->positioned = obj->touch_x != 0.0f || obj->touch_y != 0.0f;
        obj->linked = obj->target = obj->level = obj->placer = obj->bites = -1;
        obj->item = -1;
        switch (obj->group) {
        case AI_COOK_FOOD:
            obj->item = (int)(u64_at(o + l->object_item) & 0x1ffffff);
            obj->target = linked_word(o + l->food_target);
            obj->quality = f32_at(o + l->food_quality);
            break;
        case AI_COOK_COOKWARE:
            obj->linked = linked_word(o + l->vessel_food);
            obj->level = (int8_t)u8_at(o + l->utensil_level);
            obj->placer = i32_at(o + l->utensil_placer);
            break;
        case AI_COOK_PLATE:
            obj->linked = linked_word(o + l->vessel_food);
            obj->bites = i32_at(o + l->plate_bites);
            break;
        case AI_COOK_STATION:
            obj->linked = linked_word(o + l->vessel_food);
            read_controls(o, obj);
            break;
        default: obj->linked = linked_word(o + l->vessel_food); break;
        }
    }
}

static AiCookSeatKind seat_kind(uint64_t record) {
    const Layout *l = &build->layout;
    const int32_t kind = i32_at(record + l->seat_kind);
    if (kind == -1) return AI_COOK_SEAT_EMPTY;
    if (kind != 0) return AI_COOK_SEAT_REMOTE;
    return (uint32_t)i32_at(record + l->seat_flags) & 1u ? AI_COOK_SEAT_AI : AI_COOK_SEAT_HUMAN;
}

/* The manager frame runs its cooking branch only in phase 0 with frames left on the timer; the game's own
 * "camp is interactive" test also wants no camp window (tutorial or message) open. */
static const char *camp_gate(uint64_t manager, uint64_t ui, uint64_t timer, int frames_left) {
    const Layout *l = &build->layout;
    if (!timer) return "no camp timer";
    if (u8_at(manager + l->manager_phase) != l->cooking_phase) return "camp phase is not cooking";
    if (frames_left <= 0) return "timer at zero";
    if (u8_at(timer + l->timer_paused)) return "timer paused";
    if (u64_at(ui + l->ui_window)) return "camp window open";
    return NULL;
}

/* The cursor's +0x3910 keeps the interface (object +0x3e8) of the last object it held; it counts as carried only while
 * that object is in its carried state. */
static int held_object(const AiCookWorld *w, uint64_t iface) {
    for (int i = 0; iface && i < w->object_count; ++i)
        if (iface == w->objects[i].address + build->layout.held_offset) return i;
    return -1;
}

static int carried_state(const AiCookObject *o) {
    return (o->group == AI_COOK_FOOD && o->state == AI_COOK_FOOD_HELD) ||
           (o->group == AI_COOK_CARRIER && o->state == AI_COOK_CARRIER_CARRIED);
}

static int read_world(uint64_t manager, AiCookWorld *w, uint64_t *game_out, uint64_t records[AI_COOK_SEATS],
                      SeatNative native[AI_COOK_SEATS]) {
    const Layout *l = &build->layout;
    memset(w, 0, sizeof(*w));
    w->camp = -1;
    memset(native, 0, sizeof(SeatNative) * AI_COOK_SEATS);
    w->gate = "camp not readable";
    const uint64_t owner = u64_at(manager + l->manager_owner);
    const uint64_t units = owner ? u64_at(owner + l->owner_units) : 0;
    const uint64_t game = units ? u64_at(units + l->units_game) : 0;
    const uint64_t party = game ? u64_at(game + l->game_party) : 0;
    const uint64_t ui = game ? u64_at(game + l->game_ui) : 0;
    if (!party || !ui) return 0;
    read_objects(units, w);
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        const uint64_t record = party + l->seat_base + (uint64_t)seat * l->seat_size;
        AiCookSeat *s = &w->seats[seat];
        SeatNative *n = &native[seat];
        records[seat] = record;
        s->kind = seat_kind(record);
        s->klass = (int8_t)u8_at(record + l->record_class);
        s->participant = record;
        const int16_t unit = (int16_t)u16_at(manager + l->manager_hover_units + 2u * (unsigned)seat);
        s->hover_unit = unit < 0 ? -1 : unit;
        n->held_object = -1;
        n->cursor = u64_at(units + l->units_cursors + (uint64_t)seat * l->cursor_stride);
        n->controller = n->cursor ? u64_at(n->cursor + l->cursor_controller) : 0;
        s->has_cursor = n->cursor && n->controller;
        if (!s->has_cursor) continue;
        s->active = u8_at(n->cursor + l->cursor_active);
        s->x = f32_at(n->cursor + l->cursor_x);
        s->y = f32_at(n->cursor + l->cursor_y);
        s->press_latch = u8_at(n->controller + l->controller_press_latch);
        n->held_iface = u64_at(n->cursor + l->cursor_held);
        n->held_object = held_object(w, n->held_iface);
        if (n->held_object >= 0 && carried_state(&w->objects[n->held_object])) s->held = w->objects[n->held_object].address;
    }
    const uint64_t timer = u64_at(ui + l->ui_timer);
    w->frames_left = timer ? i32_at(timer + l->timer_frames) : 0;
    w->tutorial_step = u8_at(manager + l->manager_tutorial);
    w->tutorial_active = w->tutorial_step != 0 && w->tutorial_step != l->tutorial_done;
    w->score_total = i32_at(manager + l->manager_score);
    const int camp = owner ? i32_at(owner + l->owner_camp) : -1;
    w->camp = camp >= 0 && camp < 3 ? camp : -1;
    w->gate = camp_gate(manager, ui, timer, w->frames_left);
    w->playing = w->gate == NULL;
    *game_out = game;
    return 1;
}

static void read_pad(uint64_t game, uint64_t record, CookingCaptureSeat *c) {
    const Layout *l = &build->layout;
    const uint64_t pads_base = u64_at(game + l->game_pads);
    const uint32_t pad_index = u8_at(record + l->seat_pad);
    if (!pads_base || pad_index > 3) return;
    const uint64_t pad = pads_base + pad_index * l->pad_size;
    for (int i = 0; i < PAD_BUTTONS; ++i)
        if (u8_at(pad + l->pad_buttons + (uint64_t)i * l->button_size)) c->buttons_held |= 1u << i;
    /* As 0x44930 tests an action: a device source decides alone (its pointer is not followed here); otherwise any raw
     * button of the action. */
    static const int actions[3] = {1, 0x29, 0x2a};
    for (int a = 0; a < 3; ++a) {
        const uint64_t action = pad + l->pad_actions + (uint64_t)actions[a] * l->action_size;
        if (u64_at(action + l->action_source)) {
            c->actions_source |= 1u << a;
            continue;
        }
        int count = u8_at(action + l->action_count);
        if (count > 4) count = 4;
        for (int r = 0; r < count; ++r) {
            const int32_t raw = i32_at(action + l->action_raw + 4u * (uint32_t)r);
            if (raw >= 0 && raw < PAD_BUTTONS && (c->buttons_held >> raw & 1u)) c->actions_held |= 1u << a;
        }
    }
    c->pad_valid = 1;
    if (!image_base) return;
    const uint64_t root = u64_at((uint64_t)(uintptr_t)image_base + l->input_root);
    const uint64_t devices = root ? u64_at(root + l->input_devices) : 0;
    const uint32_t slot = (uint32_t)i32_at(pad + l->pad_slot);
    if (!devices || slot > 7) return;
    for (int i = 0; i < COOKING_CAPTURE_AXES; ++i) {
        const int32_t map = i32_at(pad + l->pad_axis_map + 4u * (uint32_t)(2 + i));
        if (map < 0 || (uint32_t)map * 4u + l->device_axes + 4u > l->device_stride) continue;
        c->axes[i] = f32_at(devices + slot * l->device_stride + l->device_axes + (uint32_t)map * 4u);
    }
}

static void read_virtual_pad(int seat, CookingCaptureSeat *c) {
    const Layout *l = &build->layout;
    for (int i = 0; i < PAD_BUTTONS; ++i)
        if (pads[seat][l->pad_buttons + (uint32_t)i * l->button_size]) c->buttons_held |= 1u << i;
    if (confirm_raw >= 0 && (c->buttons_held >> confirm_raw & 1u)) c->actions_held |= 4u;
    c->pad_valid = 1;
}

static void capture_frame(uint64_t manager, uint64_t game, const AiCookWorld *w, const uint64_t records[AI_COOK_SEATS],
                          const SeatNative native[AI_COOK_SEATS]) {
    const Layout *l = &build->layout;
    static CookingCaptureFrame f;
    memset(&f, 0, sizeof(f));
    f.frame = manager_frames;
    f.frames_left = w->frames_left;
    const uint64_t ui = u64_at(game + l->game_ui), timer = ui ? u64_at(ui + l->ui_timer) : 0;
    f.paused = timer ? u8_at(timer + l->timer_paused) : -1;
    f.phase = u8_at(manager + l->manager_phase);
    f.state = u8_at(manager + l->manager_state);
    f.tutorial_step = w->tutorial_step;
    f.window_open = ui && u64_at(ui + l->ui_window) != 0;
    f.score_total = w->score_total;
    for (int i = 0; i < w->object_count && i < COOKING_CAPTURE_OBJECTS; ++i) {
        const AiCookObject *o = &w->objects[i];
        CookingCaptureObject *c = &f.objects[f.object_count++];
        c->address = o->address;
        c->unit = o->unit;
        c->subtype = o->subtype;
        c->item = o->group == AI_COOK_FOOD ? o->item : 0;
        c->state = o->state;
        c->step = o->step;
        c->x = o->x, c->y = o->y, c->z = o->z;
        c->hit_x = o->hit_x, c->hit_y = o->hit_y, c->hit_z = o->hit_z;
        c->touch_x = o->touch_x, c->touch_y = o->touch_y;
        c->linked_unit = o->group == AI_COOK_FOOD ? -1 : o->linked;
        c->level = o->group == AI_COOK_COOKWARE ? o->level : -1;
        c->frames = i32_at(o->address + l->vessel_counter_frames);
        c->placer = o->group == AI_COOK_COOKWARE ? o->placer : -1;
        c->bites = o->group == AI_COOK_PLATE ? o->bites : -1;
        c->dishes = o->group == AI_COOK_PLATE ? i32_at(o->address + l->plate_dishes) : -1;
        c->target_unit = o->group == AI_COOK_FOOD ? o->target : -1;
        c->quality = o->group == AI_COOK_FOOD ? o->quality : 0.0f;
        if (o->group == AI_COOK_STATION) memcpy(c->control, o->control, sizeof(c->control));
    }
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        CookingCaptureSeat *c = &f.seats[seat];
        const SeatNative *n = &native[seat];
        const AiCookSeat *s = &w->seats[seat];
        c->kind = (int)s->kind;
        c->klass = s->klass;
        c->participant = s->participant;
        c->hover_unit = s->hover_unit;
        c->held_iface = n->held_iface;
        c->held_object = n->held_object;
        const AiCookObject *held = s->held ? &w->objects[n->held_object] : NULL;
        c->held_unit = !held ? -1 : held->group == AI_COOK_CARRIER ? held->linked : held->unit;
        c->confirm_button = confirm_raw;
        c->expected_unit = -1;
        if (s->kind == AI_COOK_SEAT_HUMAN) read_pad(game, records[seat], c);
        if (driven >> seat & 1u) {
            AiCookSeatStatus status;
            read_virtual_pad(seat, c);
            c->driven = 1;
            if (ai_cooking_seat_status(seat, &status)) {
                c->profile = status.profile;
                c->step = status.step;
                c->action = status.action;
                c->phase = status.phase;
                c->expected_unit = status.expected_unit;
                c->action_corr = status.corr;
            }
            c->requested_x = inputs[seat].stick_x;
            c->requested_y = inputs[seat].stick_y;
            c->requested_button = inputs[seat].button;
        }
        c->consumed_x = counters[seat].consumed_x;
        c->consumed_y = counters[seat].consumed_y;
        c->axis_reads = counters[seat].frame_axis_reads;
        c->pad_lookups = counters[seat].frame_pad_lookups;
        if (!s->has_cursor) continue;
        c->cursor = n->cursor;
        c->controller = n->controller;
        c->active = s->active;
        c->screen_x = f32_at(n->controller + l->controller_screen_x);
        c->screen_y = f32_at(n->controller + l->controller_screen_y);
        c->velocity_x = f32_at(n->controller + l->controller_velocity_x);
        c->velocity_y = f32_at(n->controller + l->controller_velocity_y);
        c->world_x = f32_at(n->cursor + l->cursor_world_x);
        c->world_y = f32_at(n->cursor + l->cursor_world_y);
        c->unit_x = s->x;
        c->unit_y = s->y;
        c->touch_state = i32_at(n->controller + l->controller_touch_state);
        c->touch_mode = u8_at(n->controller + l->controller_touch_mode);
        c->press_latch = s->press_latch;
        c->tapped = u8_at(n->controller + l->controller_tapped);
    }
    cooking_capture_frame(&f);
}

static void start_capture(void) {
    const Layout *l = &build->layout;
    static const char *const camp_names[] = {"A", "B", "C"};
    const int variant = camp_source ? camp_source() : -1;
    if (variant < 0) return;
    CookingCaptureStart start = {0};
    start.session = session_count;
    start.build = build->game;
    start.camp = variant < 3 ? camp_names[variant] : "-";
    start.solo = solo_source && solo_source();
    start.tutorial_kept = tutorial_source && tutorial_source();
    start.ai_setting = ai_cooking_enabled();
    start.seed = camp_seed;
    start.seed_overridden = camp_seed_overridden;
    if (image_base) {
        const uint64_t root = u64_at((uint64_t)(uintptr_t)image_base + l->input_root);
        const uint64_t screen = root ? u64_at(root + l->input_screen) : 0;
        if (screen) {
            start.screen_width = f32_at(screen + l->screen_width);
            start.screen_height = f32_at(screen + l->screen_height);
        }
    }
    cooking_capture_begin(&start);
}

static void print_layout(const AiCookWorld *w) {
    for (int i = 0; i < w->object_count; ++i) {
        const AiCookObject *o = &w->objects[i];
        if (o->group == AI_COOK_FOOD) continue;
        printf(LOG "layout unit %d group %d index %d subtype %d: position (%.0f, %.0f, %.0f) + hit (%.0f, %.0f, %.0f) -> touch "
                   "(%.0f, %.0f)%s, state 0x%02x, linked %d\n",
               o->unit, (int)o->group, o->index, o->subtype, o->x, o->y, o->z, o->hit_x, o->hit_y, o->hit_z, o->touch_x,
               o->touch_y, o->positioned ? "" : " (origin: aimed through verified hover points)", (unsigned)o->state, o->linked);
    }
}

static void print_status(uint64_t manager, const AiCookWorld *w, int enabled, const char *gate) {
    const Layout *l = &build->layout;
    int ai_seats = 0, ingredients = 0, pots_free = 0;
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) ai_seats += w->seats[seat].kind == AI_COOK_SEAT_AI;
    for (int i = 0; i < w->object_count; ++i)
        ingredients += w->objects[i].group == AI_COOK_FOOD && w->objects[i].state == AI_COOK_IDLE;
    for (int pot = 0; pot < AI_COOK_POTS; ++pot) pots_free += ai_cooking_pot_state(w, pot) == AI_COOK_POT_AVAILABLE;
    printf(LOG "camp status: frames %u, AI driving frames %u, setting %s, state 0x%02x phase %d, timer %d frames (%.1f s), "
               "tutorial step %d%s, objects %d (idle food %d, free cookware %d), AI seats %d, gate %s\n",
           manager_frames, driving_frames, enabled ? "on" : "off", u8_at(manager + l->manager_state),
           u8_at(manager + l->manager_phase), w->frames_left, w->frames_left / (double)FRAMES_PER_SECOND, w->tutorial_step,
           w->tutorial_active ? " (tutorial running)" : "", w->object_count, ingredients, pots_free, ai_seats, gate ? gate : "open");
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        if (w->seats[seat].kind != AI_COOK_SEAT_AI) continue;
        SeatCounters *c = &counters[seat];
        const float moved = hypotf(w->seats[seat].x - c->last_x, w->seats[seat].y - c->last_y);
        char agent[256];
        ai_cooking_describe(w, seat, agent, sizeof(agent));
        printf(LOG "seat %d: %s, active %d, cursor (%.0f, %.0f) moved %.0f, hover %d, latch %d, stick (%.2f, %.2f) button %d, pad "
                   "lookups %u, virtual pads %u, axis reads %u, gate passes %u, human tests %u, presses %u | %s\n",
               seat, !w->seats[seat].has_cursor ? "no cursor" : driven_seat(seat) ? "driven" : gate ? gate : "waiting",
               w->seats[seat].active, w->seats[seat].x, w->seats[seat].y, moved, w->seats[seat].hover_unit, w->seats[seat].press_latch,
               inputs[seat].stick_x, inputs[seat].stick_y, inputs[seat].button, c->pad_lookups, c->virtual_pads, c->axis_reads,
               c->gate_passes, c->human_tests, c->presses, agent);
        c->last_x = w->seats[seat].x;
        c->last_y = w->seats[seat].y;
    }
}

static void begin_camp(uint64_t manager, const AiCookWorld *w) {
    static const char *const kinds[] = {"empty", "human", "CPU", "remote"};
    camp_manager = manager;
    pads_ready = 0;
    confirm_raw = -1;
    driven = 0;
    assist_reported = summary_printed = online_logged = 0;
    manager_frames = driving_frames = unreadable_frames = 0;
    memset(counters, 0, sizeof(counters));
    memset(last_inputs, 0, sizeof(last_inputs));
    memset(inputs, 0, sizeof(inputs));
    AiCookCamp camp = {0};
    const char *override = getenv(SEED_ENV);
    char *end = NULL;
    const unsigned long forced = override && *override ? strtoul(override, &end, 0) : 0;
    camp.seed_overridden = override && end && end != override && !*end;
    camp.seed = camp.seed_overridden ? (uint32_t)forced : (uint32_t)now_ms() * 2654435761u ^ (uint32_t)manager ^ session_count * 0x9e3779b9u;
    camp.session = ++session_count;
    camp_seed = camp.seed;
    camp_seed_overridden = camp.seed_overridden;
    static const char *const camp_names[] = {"A", "B", "C"};
    const int variant = camp_source ? camp_source() : -1;
    camp.camp = variant >= 0 && variant < 3 ? camp_names[variant] : "-";
    camp.build = build->game;
    solo_logged = 0;
    start_capture();
    ai_cooking_begin(&camp, w);
    printf(LOG "camp initialization, setting %s; seats:", ai_cooking_enabled() ? "on" : "off");
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat)
        printf(" [%d %s %s cursor=%s record=0x%llx]", seat, kinds[w->seats[seat].kind], w->seats[seat].klass >= 0 ? "" : "?",
               w->seats[seat].has_cursor ? "yes" : "no", (unsigned long long)w->seats[seat].participant);
    putchar('\n');
    print_layout(w);
}

static void GUEST_HOOK_ABI manager_frame_hook(GuestRegs *regs) {
    const uint64_t manager = regs->rdi;
    SeatNative native[AI_COOK_SEATS];
    uint64_t game = 0, records[AI_COOK_SEATS];
    if (!manager) return;
    camp_world_ready = 0;
    if (!read_world(manager, &camp_world, &game, records, native)) {
        if (unreadable_frames++ % STATUS_FRAMES == 0)
            printf(LOG "camp manager 0x%llx: party or camp window not readable, AI waits\n", (unsigned long long)manager);
        driven = 0;
        return;
    }
    camp_world_ready = 1;
    if (manager != camp_manager || camp_world.frames_left > last_frames_left + 120) begin_camp(manager, &camp_world);
    last_frames_left = camp_world.frames_left;
    camp_world.frame = ++manager_frames;
    int remote = 0;
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) remote |= camp_world.seats[seat].kind == AI_COOK_SEAT_REMOTE;
    if (remote && !online_logged++) puts(LOG "a remote player is seated; AI Cooking stays off in online camps");
    const int solo = solo_source && solo_source();
    if (solo && !solo_logged++) puts(LOG "reference capture session: AI input is off for this camp");
    const int enabled = ai_cooking_enabled() && !remote && !solo;
    AiCookInput out[AI_COOK_SEATS];
    if (solo) {
        memset(out, 0, sizeof(out));
        ai_cooking_learn_hover(&camp_world);
    } else {
        ai_cooking_frame(&camp_world, enabled, out);
    }
    unsigned mask = solo ? 0 : ai_cooking_driven_mask();
    if (mask && !pads_ready) {
        pads_ready = build_pads(game, records[0]);
        if (!pads_ready) puts(LOG "the player's pad was not found; AI cursors stay native");
    }
    if (!pads_ready) mask = 0;
    memcpy(seat_records, records, sizeof(seat_records));
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) controllers[seat] = native[seat].controller;
    if (cooking_capture_active()) {
        driven = mask;
        for (int seat = 0; seat < AI_COOK_SEATS; ++seat) inputs[seat] = (mask >> seat & 1u) ? out[seat] : (AiCookInput){0};
        capture_frame(manager, game, &camp_world, records, native);
    }
    for (int seat = 0; seat < AI_COOK_SEATS; ++seat) {
        inputs[seat] = (mask >> seat & 1u) ? out[seat] : (AiCookInput){0};
        if (pads_ready) press_confirm(seat, inputs[seat].button);
        last_inputs[seat] = inputs[seat];
        counters[seat].frame_axis_reads = counters[seat].frame_pad_lookups = 0;
    }
    driven = mask;
    driving_frames += mask != 0;
    last_frame_ms = now_ms();
    const char *gate = remote ? "remote player seated" : camp_world.gate ? camp_world.gate : !enabled ? "setting off" : NULL;
    if (manager_frames % STATUS_FRAMES == 1) print_status(manager, &camp_world, enabled, gate);
    if (ai_cooking_served_any() && !assist_reported) {
        assist_reported = 1;
        if (assist_observer) assist_observer();
    }
    if (u8_at(manager + build->layout.manager_phase) != build->layout.cooking_phase && camp_world.frames_left <= 0 &&
        !summary_printed) {
        summary_printed = 1;
        puts(LOG "camp completion");
        print_status(manager, &camp_world, enabled, gate);
        ai_cooking_print_summary(&camp_world);
        cooking_capture_end("camp completion");
    }
}

static const AiCookObject *camp_object_at(uint64_t address) {
    if (!camp_world_ready || now_ms() - last_frame_ms >= FRESH_MS) return NULL;
    for (int i = 0; i < camp_world.object_count; ++i)
        if (camp_world.objects[i].address == address) return &camp_world.objects[i];
    return NULL;
}

/* Observes the station click handler (0x3815a0: rdi station, esi seat, rdx click point) and names the branch it takes:
 * cookware level > 0, a cursor carrying nothing, then the stir control while the level is below 3, else the remove
 * control; any other point returns without a command. */
static void GUEST_HOOK_ABI station_click_hook(GuestRegs *regs) {
    const AiCookObject *station = camp_object_at(regs->rdi);
    const int seat = (int)(int32_t)regs->rsi;
    if (!station || station->group != AI_COOK_STATION || seat < 0 || seat >= AI_COOK_SEATS || !regs->rdx) return;
    const float x = f32_at(regs->rdx), y = f32_at(regs->rdx + 4);
    const float *stir = station->control[AI_COOK_CONTROL_STIR], *remove = station->control[AI_COOK_CONTROL_REMOVE];
    const AiCookObject *pot = ai_cooking_object_of(&camp_world, AI_COOK_COOKWARE, station->index);
    const int level = pot ? (int8_t)u8_at(pot->address + build->layout.utensil_level) : -1;
    const char *branch;
    int accepted = 0;
    if (level <= 0) branch = "cookware level is 0 or empty";
    else if (camp_world.seats[seat].held) branch = "the cursor carries an object";
    else if (level < build->layout.stir_level_limit && in_control(stir, x, y)) branch = "STIR", accepted = 1;
    else if (in_control(remove, x, y)) branch = "REMOVE", accepted = 1;
    else if (in_control(stir, x, y)) branch = "point on the stir control at level 3 or more";
    else branch = "point outside the stir and remove controls";
    ai_cooking_native_click(seat, AI_COOK_STATION, station->index, branch, accepted, x, y);
}

/* Observes the plate click handler (0x389a50: rdi plate, esi seat): a carried dish goes onto an empty plate; with an
 * empty cursor only the plate's owner eats from it. */
static void GUEST_HOOK_ABI plate_click_hook(GuestRegs *regs) {
    const AiCookObject *plate = camp_object_at(regs->rdi);
    const int seat = (int)(int32_t)regs->rsi;
    if (!plate || plate->group != AI_COOK_PLATE || seat < 0 || seat >= AI_COOK_SEATS) return;
    const AiCookObject *held = camp_object_at(camp_world.seats[seat].held);
    const int food = linked_word(regs->rdi + build->layout.vessel_food);
    const char *branch;
    int accepted = 0;
    if (held && held->group == AI_COOK_CARRIER) branch = food < 0 ? (accepted = 1, "SERVE") : "plate already holds food";
    else if (held) branch = "carrying food that is not a dish";
    else if (food < 0) branch = "plate is empty";
    else if (plate->index != seat) branch = "not the plate's owner";
    else branch = "EAT", accepted = 1;
    ai_cooking_native_click(seat, AI_COOK_PLATE, plate->index, branch, accepted, camp_world.seats[seat].x, camp_world.seats[seat].y);
}

/* Every cursor's update asks for its pad first, so the lookups per seat count the native cursor updates. */
static void GUEST_HOOK_ABI get_pad_hook(GuestRegs *regs) {
    const int seat = any_seat_of_controller(regs->rdi);
    if (seat < 0) return;
    ++counters[seat].pad_lookups;
    ++counters[seat].frame_pad_lookups;
    if (!driven_seat(seat)) return;
    ++counters[seat].virtual_pads;
    regs->rax = (uint64_t)(uintptr_t)pads[seat];
    regs->skip = 1;
}

/* The axis reader takes the stick from the device the pad is bound to, not from the pad object. */
static void GUEST_HOOK_ABI pad_axis_hook(GuestRegs *regs) {
    const int seat = seat_of_pad(regs->rdi);
    if (seat < 0) return;
    ++counters[seat].axis_reads;
    ++counters[seat].frame_axis_reads;
    const int axis = (int)(int32_t)regs->rsi;
    const float value = axis == 2 || axis == 4 ? inputs[seat].stick_x : axis == 3 || axis == 5 ? inputs[seat].stick_y : 0.0f;
    if (axis == 2 || axis == 4) counters[seat].consumed_x = value;
    if (axis == 3 || axis == 5) counters[seat].consumed_y = value;
    memset(regs->xmm[0], 0, sizeof(regs->xmm[0]));
    memcpy(regs->xmm[0], &value, sizeof(value));
    regs->skip = 1;
}

/* `mov ecx,[rcx]; test [rax+0x21e4],ecx`: a zero mask lets a driven AI seat's cursor run. */
static void GUEST_HOOK_ABI cursor_gate_hook(GuestRegs *regs) {
    const int seat = seat_of_record(regs->rax);
    if (seat < 0) return;
    ++counters[seat].gate_passes;
    regs->rcx = (uint64_t)(uintptr_t)&kZero;
}

/* `mov eax,[rax]; test [rcx+0x21e4],eax`. */
static void GUEST_HOOK_ABI touch_gate_hook(GuestRegs *regs) {
    if (seat_of_record(regs->rcx) >= 0) regs->rax = (uint64_t)(uintptr_t)&kZero;
}

/* A replaced call of the local-human test (rdi the seat): true for a driven AI seat. */
static void GUEST_HOOK_ABI human_touch_hook(GuestRegs *regs) {
    const int seat = seat_of_record(regs->rdi);
    if (seat < 0) return;
    ++counters[seat].human_tests;
    regs->rax = 1;
    regs->skip = 1;
}

/* A replaced call of the seat's pad lookup. */
static void GUEST_HOOK_ABI confirm_pad_hook(GuestRegs *regs) {
    const int seat = seat_of_record(regs->rdi);
    if (seat < 0) return;
    regs->rax = (uint64_t)(uintptr_t)pads[seat];
    regs->skip = 1;
}

static const GuestHookHandler kHandlers[AI_COOK_SITE_COUNT] = {
    manager_frame_hook, get_pad_hook,     pad_axis_hook,    cursor_gate_hook,  touch_gate_hook,
    human_touch_hook,   human_touch_hook, human_touch_hook, human_touch_hook, confirm_pad_hook,
    station_click_hook, plate_click_hook};
static const char *const kNames[AI_COOK_SITE_COUNT] = {
    "camp manager frame", "cursor pad",         "pad axis",          "cursor seat gate", "touch seat gate",
    "touch human test A", "touch human test B", "touch human test C", "confirm human test", "confirm pad",
    "station click handler", "plate click handler"};

static const Build *find_build(const char *game) {
    for (size_t i = 0; game && i < sizeof(kBuilds) / sizeof(kBuilds[0]); ++i)
        if (!strcmp(game, kBuilds[i].game)) return &kBuilds[i];
    return NULL;
}

size_t ai_cooking_stub_bytes(const char *game) {
    return find_build(game) ? AI_COOK_SITE_COUNT * guest_hook_stub_size() : 0;
}

int ai_cooking_install(uint8_t *image, uint64_t size, uint64_t entry, const char *game, int online, uint8_t *stubs,
                       size_t stubs_size) {
    installed = 0;
    const Build *b = find_build(game);
    if (!b) {
        printf("AI Cooking: unavailable for %s: the camp sites are not verified\n", game ? game : "an unknown game build");
        return 0;
    }
    if (online) {
        puts("AI Cooking: unavailable while Online Play is on (offline camps only)");
        return 0;
    }
    GuestHook hooks[AI_COOK_SITE_COUNT];
    for (int i = 0; i < AI_COOK_SITE_COUNT; ++i) {
        hooks[i] = (GuestHook){kNames[i], b->sites[i].offset, b->sites[i].length, {0}, kHandlers[i]};
        memcpy(hooks[i].original, b->sites[i].original, b->sites[i].length);
    }
    const GuestImageId id = {b->image_bytes, b->entry};
    size_t bad = 0;
    const GuestHookStatus status =
        guest_hooks_install(image, size, entry, &id, hooks, AI_COOK_SITE_COUNT, stubs, stubs_size, &bad);
    if (status != GUEST_HOOK_OK) {
        printf("AI Cooking: unavailable for %s: %s (%s)\n", game, guest_hook_status_text(status), hooks[bad].name);
        return 0;
    }
    build = b;
    installed = 1;
    image_base = image;
    image_bytes = size;
    ai_cooking_set_event_sink(cooking_capture_ai_event);
    cooking_capture_set_campcmd_observer(ai_cooking_native_message);
    AiCookFood table[64];
    int first = 0;
    const int items = ai_cooking_read_food_table(image, size, game, table, 64, &first);
    ai_cooking_set_food_table(table, first, items);
    if (!items) puts("AI Cooking: the game's food table was not found; ingredient choices ignore cooking times");
    printf("AI Cooking: available (%s), setting %s\n", game, ai_cooking_enabled() ? "on" : "off");
    return 1;
}

size_t ai_cooking_build_sites(const char *game, uint32_t offsets[], uint8_t lengths[], const uint8_t **originals) {
    const Build *b = find_build(game);
    if (!b) return 0;
    for (int i = 0; i < AI_COOK_SITE_COUNT; ++i) {
        offsets[i] = b->sites[i].offset;
        lengths[i] = b->sites[i].length;
        originals[i] = b->sites[i].original;
    }
    return AI_COOK_SITE_COUNT;
}

int ai_cooking_read_food_table(const uint8_t *image, uint64_t size, const char *game, AiCookFood *out, int capacity, int *first_item) {
    const Build *b = find_build(game);
    if (!b || !image || !out || !first_item) return 0;
    const Layout *l = &b->layout;
    if ((int)l->food_count > capacity || l->params_base + (uint64_t)l->food_count * l->params_stride > size) return 0;
    for (uint32_t i = 0; i < l->food_count; ++i) {
        const uint8_t *record = image + l->params_base + (uint64_t)i * l->params_stride;
        int32_t index, value, special, total = 0;
        memcpy(&index, record, sizeof(index));
        if (index != (int32_t)i) return 0;
        memcpy(&value, record + l->params_value, sizeof(value));
        memcpy(&special, record + l->params_special, sizeof(special));
        for (int level = 0; level < 3; ++level) {
            int32_t frames;
            memcpy(&frames, record + l->params_duration + level * 4, sizeof(frames));
            out[i].level_frames[level] = frames;
            total += frames;
        }
        out[i].total_frames = total;
        out[i].value = value;
        out[i].special = special == 1;
        for (int block = 0; block < 2; ++block)
            for (int kind = 0; kind < 4; ++kind) {
                int32_t bonus;
                memcpy(&bonus, record + l->params_bonus[block] + 4 * kind, sizeof(bonus));
                out[i].bonus[block][kind] = bonus;
            }
        for (int type = 0; type < 5; ++type) memcpy(&out[i].seasoning[type], record + l->params_seasoning + 4 * type, sizeof(float));
    }
    *first_item = (int)l->food_first;
    return (int)l->food_count;
}

int ai_cooking_select_build_for_tests(const char *game) {
    build = find_build(game);
    camp_manager = 0;
    driven = 0;
    pads_ready = 0;
    confirm_raw = -1;
    return build != NULL;
}

void ai_cooking_run_handler_for_tests(int site, GuestRegs *regs) {
    if (build && site >= 0 && site < AI_COOK_SITE_COUNT) kHandlers[site](regs);
}

int ai_cooking_read_camp_for_tests(uint64_t manager, AiCookWorld *world) {
    SeatNative native[AI_COOK_SEATS];
    uint64_t game = 0, records[AI_COOK_SEATS];
    return build && read_world(manager, world, &game, records, native);
}

int ai_cooking_confirm_button_for_tests(void) {
    return pads_ready ? confirm_raw : -1;
}
