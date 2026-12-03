/* DEBUG_SAULO: observational Cooking Camp capture. */
#include "cooking_capture.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#endif

#define TAG "DEBUG_SAULO cooking capture: "

enum {
    BUFFER_BYTES = 1 << 23,
    FLUSH_BYTES = 1 << 19,
    LINE_BYTES = 4096,
    FLUSH_FRAMES = 120,
    STILL_SAMPLE_FRAMES = 10,
    TICK_FRAMES = 60,
    ATTRIBUTION_FRAMES = 90,
    FOOD_FIRST_SUBTYPE = 0x10,
    HELD_OFFSET = 0x3e8,
    EVENT_KINDS = 96,
    ADDRESS_GENERATIONS = 256,
    PENDING_SEASONINGS = 8
};

/* Message classes by vtable (image offset of the class symbol; objects point 0x10 past it); every camp message class
 * names itself through the getter at vptr+0x38 (`lea rax,[name]; ret`). */
enum { CLASS_CAMPCMD = 0xb0bee0, CLASS_CURSOR_REQUEST = 0xb0bce0, CLASS_CURSOR_NOTIFY = 0xb0bd60, NAME_GETTER = 0x38 };
/* The CAMPCMD sender at 0x37e820 builds it in a 0x150-byte frame and writes up to +0x144. */
enum { CAMPCMD_SUB = 0x2e, CAMPCMD_FLAGS = 0x2a, CAMPCMD_MASK = 0x11c, CAMPCMD_SEAT = 0x120, CAMPCMD_TARGET = 0x124,
       CAMPCMD_MODE = 0x139, CAMPCMD_X = 0x13c, CAMPCMD_Y = 0x140, CURSOR_SEAT = 0x28, CURSOR_UNIT = 0x2c };
/* Object sizes of the camp classes (subtypes 0-3, 4-7, 8-11, 12-15, 16+): bounds for pointer containment only. */
static const uint32_t kClassBytes[5] = {0x4190, 0x3bc0, 0x4cc0, 0x4190, 0x3bf0};

static const uint8_t *image;
static uint64_t image_size;
static char log_path[1024];
static FILE *file;
static char path[1100];
static char buffer[BUFFER_BYTES];
static size_t used;
static uint64_t sequence, dropped, write_failures, events, bytes, start_us;
static uint32_t frame_now, frames_seen;
static int frames_left_now;
static unsigned session_id;
static char camp_name[8], build_name[32];
static CookingCaptureFrame previous;
static int have_previous;
static int oid_now[COOKING_CAPTURE_OBJECTS], oid_previous[COOKING_CAPTURE_OBJECTS], next_oid;
static uint64_t gen_address[ADDRESS_GENERATIONS];
static int gen_count[ADDRESS_GENERATIONS], gen_entries;
static unsigned correlation[COOKING_CAPTURE_SEATS], next_correlation;
static uint32_t correlation_frame[COOKING_CAPTURE_SEATS];
static uint32_t button_since[COOKING_CAPTURE_SEATS][COOKING_CAPTURE_BUTTONS];
static uint32_t still_frame[COOKING_CAPTURE_SEATS];
static int confirm_held[COOKING_CAPTURE_SEATS];
static unsigned presses[COOKING_CAPTURE_SEATS], observed_actions[COOKING_CAPTURE_SEATS], messages;
static int carrier_actor[4];
static int season_unit[PENDING_SEASONINGS], season_actor[PENDING_SEASONINGS], season_target[PENDING_SEASONINGS];
static int last_campcmd_seat, last_campcmd_sub;
static uint32_t last_campcmd_frame;
static char event_names[EVENT_KINDS][40];
static uint64_t event_counts[EVENT_KINDS];
static CookingCaptureSeat context[COOKING_CAPTURE_SEATS];
static int have_context;
static int event_kinds;
static int exit_registered;
static void (*campcmd_observer)(int seat, int sub, int mode, int target);

static uint64_t now_us(void) {
#ifdef _WIN32
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    return (uint64_t)(counter.QuadPart / frequency.QuadPart) * 1000000u +
           (uint64_t)(counter.QuadPart % frequency.QuadPart) * 1000000u / (uint64_t)frequency.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
#endif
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

static int16_t i16_at(uint64_t a) {
    int16_t v;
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

void cooking_capture_configure(const uint8_t *game_image, uint64_t size, const char *game_log) {
    image = game_image;
    image_size = size;
    snprintf(log_path, sizeof(log_path), "%s", game_log ? game_log : "");
}

int cooking_capture_file_name(const char *game_log, unsigned session, char *out, size_t size) {
    if (!game_log || !*game_log || !out || !size) return 0;
    size_t base = strlen(game_log);
    if (base > 4 && !strcmp(game_log + base - 4, ".log")) base -= 4;
    const int n = session > 1 ? snprintf(out, size, "%.*s_cooking_capture_%u.jsonl", (int)base, game_log, session)
                              : snprintf(out, size, "%.*s_cooking_capture.jsonl", (int)base, game_log);
    return n > 0 && (size_t)n < size;
}

static void flush_buffer(void) {
    if (!file || !used) return;
    if (fwrite(buffer, 1, used, file) != used) ++write_failures;
    fflush(file);
    used = 0;
}

/* Ready JSON text only: escapes quotes, backslashes and control characters of `text` into `out`. */
static void escape(const char *text, char *out, size_t size) {
    size_t n = 0;
    for (const char *c = text ? text : ""; *c && n + 7 < size; ++c) {
        const unsigned char ch = (unsigned char)*c;
        if (ch == '"' || ch == '\\') out[n++] = '\\', out[n++] = (char)ch;
        else if (ch < 0x20) n += (size_t)snprintf(out + n, size - n, "\\u%04x", ch);
        else out[n++] = (char)ch;
    }
    out[n] = 0;
}

static void count_event(const char *name) {
    for (int i = 0; i < event_kinds; ++i)
        if (!strcmp(event_names[i], name)) {
            ++event_counts[i];
            return;
        }
    if (event_kinds < EVENT_KINDS) {
        snprintf(event_names[event_kinds], sizeof(event_names[0]), "%s", name);
        event_counts[event_kinds++] = 1;
    }
}

static const char *kind_name(int kind) {
    static const char *const names[] = {"empty", "human", "CPU", "remote"};
    return kind >= 0 && kind < 4 ? names[kind] : "unknown";
}

static const char *class_name(int klass) {
    static const char *const names[] = {"fighter", "amazon", "elf", "dwarf", "sorceress", "wizard"};
    return klass >= 0 && klass < 6 ? names[klass] : "unknown";
}

/* `ai` events carry their own profile and flow step. */
static void emit_line(const char *name, int seat, int ai, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void emit_line(const char *name, int seat, int ai, const char *fmt, ...) {
    if (!file) return;
    char line[LINE_BYTES], fields[LINE_BYTES];
    fields[0] = 0;
    int extra = 0;
    if (fmt) {
        va_list args;
        va_start(args, fmt);
        extra = vsnprintf(fields, sizeof(fields), fmt, args);
        va_end(args);
    }
    int n = snprintf(line, sizeof(line), "{\"seq\":%llu,\"f\":%u,\"t_us\":%llu,\"ev\":\"%s\",\"sid\":%u,\"camp\":\"%s\",\"build\":\"%s\",\"rem\":%d",
                     (unsigned long long)sequence, frame_now, (unsigned long long)(now_us() - start_us), name, session_id, camp_name,
                     build_name, frames_left_now);
    if (seat >= 0 && seat < COOKING_CAPTURE_SEATS) {
        const CookingCaptureSeat *s = &context[seat];
        n += snprintf(line + n, sizeof(line) - (size_t)n, ",\"seat\":%d,\"actor_kind\":\"%s\",\"class\":\"%s\",\"pid\":\"0x%llx\"", seat,
                      have_context ? kind_name(s->kind) : "unknown", have_context ? class_name(s->klass) : "unknown",
                      (unsigned long long)s->participant);
        if (!ai && have_context && s->driven && s->step)
            n += snprintf(line + n, sizeof(line) - (size_t)n, ",\"profile\":%d,\"flow_step\":\"%s\"", s->profile, s->step);
        if (correlation[seat]) n += snprintf(line + n, sizeof(line) - (size_t)n, ",\"corr\":\"c%u\"", correlation[seat]);
    }
    if (extra < 0 || (size_t)extra >= sizeof(fields) || n <= 0 || (size_t)n >= sizeof(line)) {
        ++dropped;
        return;
    }
    if (extra > 0) n += snprintf(line + n, sizeof(line) - (size_t)n, ",%s", fields);
    if (n <= 0 || (size_t)n + 3 > sizeof(line)) {
        ++dropped;
        return;
    }
    line[n++] = '}';
    line[n++] = '\n';
    if (used + (size_t)n > sizeof(buffer)) flush_buffer();
    if (used + (size_t)n > sizeof(buffer)) {
        ++dropped;
        return;
    }
    memcpy(buffer + used, line, (size_t)n);
    used += (size_t)n;
    bytes += (uint64_t)n;
    ++sequence;
    ++events;
    count_event(name);
    if (used >= FLUSH_BYTES) flush_buffer();
}

#define emit(name, seat, ...) emit_line(name, seat, 0, __VA_ARGS__)

int cooking_capture_active(void) {
    return file != NULL;
}

const char *cooking_capture_path(void) {
    return file ? path : "";
}

CookingCaptureStats cooking_capture_stats(void) {
    CookingCaptureStats s = {events, dropped, write_failures, bytes};
    return s;
}

static int group_index(int subtype) {
    return subtype < 4 ? 0 : subtype < 8 ? 1 : subtype < 0xc ? 2 : subtype < FOOD_FIRST_SUBTYPE ? 3 : 4;
}

static const char *group_of(int subtype) {
    static const char *const names[] = {"A", "B", "C", "D", "E"};
    return names[group_index(subtype)];
}

static int generation_of(uint64_t address, int bump) {
    for (int i = 0; i < gen_entries; ++i)
        if (gen_address[i] == address) return bump ? ++gen_count[i] : gen_count[i];
    if (gen_entries < ADDRESS_GENERATIONS) {
        gen_address[gen_entries] = address;
        gen_count[gen_entries++] = 0;
    }
    return 0;
}

static int object_json(const CookingCaptureObject *o, int index, int oid, char *out, size_t size) {
    if (group_index(o->subtype) == 0)
        return snprintf(out, size,
                        "\"object\":%d,\"oid\":%d,\"gen\":%d,\"address\":\"0x%llx\",\"unit\":%d,\"group\":\"A\",\"subtype\":%d,\"state\":%d,"
                        "\"step\":%d,\"pos\":[%.2f,%.2f,%.2f],\"touch\":[%.2f,%.2f],\"stir_control\":[%.1f,%.1f,%.1f,%.1f],"
                        "\"remove_control\":[%.1f,%.1f,%.1f,%.1f]",
                        index, oid, generation_of(o->address, 0), (unsigned long long)o->address, o->unit, o->subtype, o->state,
                        o->step, o->x, o->y, o->z, o->touch_x, o->touch_y, o->control[0][0], o->control[0][1], o->control[0][2],
                        o->control[0][3], o->control[1][0], o->control[1][1], o->control[1][2], o->control[1][3]);
    return snprintf(out, size,
                    "\"object\":%d,\"oid\":%d,\"gen\":%d,\"address\":\"0x%llx\",\"unit\":%d,\"group\":\"%s\",\"subtype\":%d,\"item\":%d,"
                    "\"state\":%d,\"step\":%d,\"pos\":[%.2f,%.2f,%.2f],\"hit\":[%.2f,%.2f,%.2f],\"touch\":[%.2f,%.2f],"
                    "\"linked_unit\":%d,\"level\":%d,\"frames\":%d,\"placer\":%d,\"bites\":%d,\"dishes\":%d,\"target_unit\":%d,"
                    "\"quality\":%.3f",
                    index, oid, generation_of(o->address, 0), (unsigned long long)o->address, o->unit, group_of(o->subtype),
                    o->subtype, o->item, o->state, o->step, o->x, o->y, o->z, o->hit_x, o->hit_y, o->hit_z, o->touch_x, o->touch_y,
                    o->linked_unit, o->level, o->frames, o->placer, o->bites, o->dishes, o->target_unit, o->quality);
}

static void capture_at_exit(void) {
    cooking_capture_end("process exit");
}

int cooking_capture_begin(const CookingCaptureStart *start) {
    cooking_capture_end("a new capture begins");
    if (!start || !cooking_capture_file_name(log_path, start->session, path, sizeof(path))) {
        puts(TAG "not started: the game log path is unknown");
        return 0;
    }
    file = fopen(path, "wb");
    if (file && !exit_registered) exit_registered = !atexit(capture_at_exit);
    if (!file) {
        printf(TAG "not started: %s could not be created\n", path);
        return 0;
    }
    used = 0;
    sequence = dropped = write_failures = events = bytes = 0;
    frame_now = frames_seen = 0;
    frames_left_now = 0;
    have_previous = have_context = 0;
    memset(context, 0, sizeof(context));
    next_oid = gen_entries = event_kinds = 0;
    next_correlation = messages = 0;
    session_id = start->session;
    snprintf(camp_name, sizeof(camp_name), "%s", start->camp ? start->camp : "-");
    snprintf(build_name, sizeof(build_name), "%s", start->build ? start->build : "?");
    memset(&previous, 0, sizeof(previous));
    memset(correlation, 0, sizeof(correlation));
    memset(correlation_frame, 0, sizeof(correlation_frame));
    memset(button_since, 0, sizeof(button_since));
    memset(still_frame, 0, sizeof(still_frame));
    memset(confirm_held, 0, sizeof(confirm_held));
    memset(presses, 0, sizeof(presses));
    memset(observed_actions, 0, sizeof(observed_actions));
    for (int i = 0; i < 4; ++i) carrier_actor[i] = -1;
    for (int i = 0; i < PENDING_SEASONINGS; ++i) season_unit[i] = -1;
    last_campcmd_seat = last_campcmd_sub = -1;
    last_campcmd_frame = 0;
    start_us = now_us();
    char wall[32] = "unknown";
    struct timespec t;
    if (timespec_get(&t, TIME_UTC)) {
        const time_t seconds = t.tv_sec;
        struct tm utc;
#ifdef _WIN32
        gmtime_s(&utc, &seconds);
#else
        gmtime_r(&seconds, &utc);
#endif
        snprintf(wall, sizeof(wall), "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                 utc.tm_hour, utc.tm_min, utc.tm_sec, (long)(t.tv_nsec / 1000000));
    }
    char file_json[1200];
    escape(path, file_json, sizeof(file_json));
    emit("CAPTURE_START", -1,
         "\"version\":%d,\"wall_clock_utc\":\"%s\",\"session\":%u,\"mode\":\"%s\",\"tutorial\":\"%s\",\"ai_setting\":%d,"
         "\"seed\":\"0x%08x\",\"seed_source\":\"%s\",\"simulation_hz\":60,\"native_screen\":[%.1f,%.1f],\"file\":\"%s\"",
         COOKING_CAPTURE_VERSION, wall, start->session, start->solo ? "solo reference (Ctrl+F3)" : "party (Ctrl+F4/F5/F6)",
         start->tutorial_kept ? "kept" : "skipped", start->ai_setting, start->seed,
         start->seed_overridden ? "DCP_DEBUG_SAULO_AI_COOKING_SEED" : "random", start->screen_width, start->screen_height, file_json);
    flush_buffer();
    printf(TAG "capture started at %s UTC, session %u, %s: %s\n", wall, start->session, start->solo ? "solo reference" : "party",
           path);
    return 1;
}

void cooking_capture_end(const char *why) {
    if (!file) return;
    char reason[200], counts[2400];
    escape(why, reason, sizeof(reason));
    size_t n = 0;
    counts[0] = 0;
    for (int i = 0; i < event_kinds && n < sizeof(counts) - 48; ++i)
        n += (size_t)snprintf(counts + n, sizeof(counts) - n, "%s\"%s\":%llu", i ? "," : "", event_names[i],
                              (unsigned long long)event_counts[i]);
    emit("CAPTURE_END", -1,
         "\"reason\":\"%s\",\"frames\":%u,\"events\":%llu,\"dropped\":%llu,\"write_failures\":%llu,\"bytes\":%llu,\"messages\":%u,"
         "\"presses\":[%u,%u,%u,%u],\"observed_actions\":[%u,%u,%u,%u],\"event_counts\":{%s}",
         reason, frames_seen, (unsigned long long)events + 1, (unsigned long long)dropped, (unsigned long long)write_failures,
         (unsigned long long)bytes, messages, presses[0], presses[1], presses[2], presses[3], observed_actions[0], observed_actions[1],
         observed_actions[2], observed_actions[3], counts);
    flush_buffer();
    fclose(file);
    file = NULL;
    printf(TAG "capture finished (%s): %llu events, %llu bytes, %llu dropped, %llu write failures, %u frames: %s\n", why,
           (unsigned long long)events, (unsigned long long)bytes, (unsigned long long)dropped, (unsigned long long)write_failures,
           frames_seen, path);
}

static void new_correlation(int seat) {
    correlation[seat] = ++next_correlation;
    correlation_frame[seat] = frame_now;
}

static int seat_holding(const CookingCaptureFrame *f, int unit) {
    for (int seat = 0; unit >= 0 && seat < COOKING_CAPTURE_SEATS; ++seat)
        if (f->seats[seat].kind && f->seats[seat].held_unit == unit) return seat;
    return -1;
}

static int seat_hovering(const CookingCaptureFrame *f, int unit) {
    for (int seat = 0; unit >= 0 && seat < COOKING_CAPTURE_SEATS; ++seat)
        if (f->seats[seat].kind && f->seats[seat].hover_unit == unit) return seat;
    return -1;
}

static const CookingCaptureObject *object_of(const CookingCaptureFrame *f, int group, int index) {
    for (int i = 0; i < f->object_count; ++i) {
        const int g = group_index(f->objects[i].subtype);
        const int base = g == 0 ? 0 : g == 1 ? 4 : g == 2 ? 8 : g == 3 ? 0xc : FOOD_FIRST_SUBTYPE;
        if (g == group && f->objects[i].subtype - base == index) return &f->objects[i];
    }
    return NULL;
}

static int cook_of_food(const CookingCaptureFrame *f, int food) {
    for (int k = 0; food >= 0 && k < 4; ++k) {
        const CookingCaptureObject *c = object_of(f, 2, k);
        if (c && c->linked_unit == food) return c->placer;
    }
    return -1;
}

/* Every observed action names who acted, how that was established, and the people the dish concerns. */
static void observed(const CookingCaptureFrame *f, const char *action, int actor, const char *how, int source, int owner,
                     int recipient, const char *detail) {
    const int sender = frame_now - last_campcmd_frame <= 3 ? last_campcmd_seat : -1;
    if (actor >= 0) ++observed_actions[actor];
    emit("ACTION_OBSERVED", actor,
         "\"action\":\"%s\",\"actor_seat\":%d,\"actor_class\":\"%s\",\"attribution_source\":\"%s\",\"source_seat\":%d,"
         "\"cookware_owner\":%d,\"recipient_seat\":%d,\"plate_owner\":%d,\"message_sender\":%d,\"last_sub\":%d,%s",
         action, actor, actor >= 0 ? class_name(f->seats[actor].klass) : "unknown", actor >= 0 ? how : "UNKNOWN", source, owner,
         recipient, recipient, sender, frame_now - last_campcmd_frame <= 3 ? last_campcmd_sub : -1, detail);
}

static void pending_season(int unit, int actor, int target) {
    int slot = 0;
    for (int i = 0; i < PENDING_SEASONINGS; ++i)
        if (season_unit[i] < 0 || season_unit[i] == unit) {
            slot = i;
            break;
        }
    season_unit[slot] = unit;
    season_actor[slot] = actor;
    season_target[slot] = target;
}

static void object_transitions(const CookingCaptureFrame *f, int index, const CookingCaptureObject *before) {
    const CookingCaptureObject *o = &f->objects[index];
    const int oid = oid_now[index];
    const int group = group_index(o->subtype), pot = group == 3 || group == 4 ? -1 : o->subtype - group * 4;
    char detail[400];
    int actor;
    const int food = group == 4, seasoning = food && o->item >= 113 && o->item <= 117;
    if (food && o->state == 0 && before->state != 0) {
        const char *how = "held_iface";
        actor = seat_holding(f, o->unit);
        if (actor < 0) actor = seat_hovering(&previous, o->unit), how = "hover_unit";
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"unit\":%d,\"item\":%d,\"evidence\":\"state %d -> 0\"", oid, o->unit, o->item,
                 before->state);
        emit("FOOD_HELD", actor, "%s", detail);
        observed(f, seasoning ? "PICK_SEASONING" : "PICK", actor, how, -1, -1, -1, detail);
    } else if (food && before->state == 0 && o->state != 0) {
        actor = seat_holding(&previous, o->unit);
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"unit\":%d,\"item\":%d,\"state\":%d,\"target_unit\":%d", oid, o->unit, o->item,
                 o->state, o->target_unit);
        emit("FOOD_RELEASED", actor, "%s", detail);
        if (seasoning && o->state == 2) {
            pending_season(o->unit, actor, o->target_unit);
            observed(f, "SEASONING_RELEASED_TOWARD_COOKWARE", actor, "held_iface", actor, -1, -1, detail);
        }
    }
    if (seasoning && before->state == 2 && o->state != 2) {
        for (int i = 0; i < PENDING_SEASONINGS; ++i)
            if (season_unit[i] == o->unit) {
                snprintf(detail, sizeof(detail), "\"oid\":%d,\"unit\":%d,\"item\":%d,\"state\":%d,\"target_unit\":%d", oid, o->unit,
                         o->item, o->state, season_target[i]);
                observed(f, "SEASONING_REJECTED", season_actor[i], "held_iface", season_actor[i], -1, -1, detail);
                season_unit[i] = -1;
            }
    }
    if (group == 2 && before->linked_unit < 0 && o->linked_unit >= 0) {
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"pot\":%d,\"cookware_unit\":%d,\"food_unit\":%d,\"placer\":%d", oid, pot, o->unit,
                 o->linked_unit, o->placer);
        emit("LINK_SET", o->placer, "%s", detail);
        observed(f, "PLACE", o->placer, "placer", o->placer, o->placer, -1, detail);
    } else if (group == 2 && before->linked_unit >= 0 && o->linked_unit < 0) {
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"pot\":%d,\"previous_unit\":%d,\"state\":%d,\"level\":%d", oid, pot,
                 before->linked_unit, o->state, o->level);
        emit("LINK_CLEARED", -1, "%s", detail);
        emit("COOKWARE_CLEANUP", -1, "%s,\"note\":\"delayed cleanup after serving; not a removal\"", detail);
    }
    if (group == 2 && o->state == 4 && before->state != 4) {
        const CookingCaptureObject *station = object_of(&previous, 0, pot);
        actor = station ? seat_hovering(&previous, station->unit) : -1;
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"pot\":%d,\"food_unit\":%d,\"level\":%d,\"station_unit\":%d", oid, pot,
                 o->linked_unit, o->level, station ? station->unit : -1);
        observed(f, "STIR", actor, "hover_unit", actor, o->placer, -1, detail);
    }
    if (group == 1 && before->linked_unit < 0 && o->linked_unit >= 0) {
        const char *how = "held_iface";
        actor = seat_holding(f, o->linked_unit);
        if (actor < 0) {
            const CookingCaptureObject *station = object_of(&previous, 0, pot);
            actor = station ? seat_hovering(&previous, station->unit) : -1;
            how = "hover_unit";
        }
        carrier_actor[pot & 3] = actor;
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"pot\":%d,\"carrier_unit\":%d,\"food_unit\":%d", oid, pot, o->unit, o->linked_unit);
        emit("LINK_SET", actor, "%s", detail);
        observed(f, "REMOVE", actor, how, actor, cook_of_food(f, o->linked_unit), -1, detail);
    } else if (group == 1 && before->linked_unit >= 0 && o->linked_unit < 0) {
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"pot\":%d,\"previous_unit\":%d", oid, pot, before->linked_unit);
        emit("LINK_CLEARED", -1, "%s", detail);
    }
    if (group == 1 && before->state == 5 && o->state == 1) {
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"pot\":%d,\"food_unit\":%d", oid, pot, o->linked_unit);
        observed(f, "DISH_RETURNED_TO_COOKWARE", carrier_actor[pot & 3], "carrier", carrier_actor[pot & 3],
                 cook_of_food(f, o->linked_unit), -1, detail);
    }
    if (group == 3 && before->linked_unit < 0 && o->linked_unit >= 0) {
        const int owner = o->subtype - 0xc;
        actor = -1;
        for (int k = 0; k < 4; ++k) {
            const CookingCaptureObject *b = object_of(&previous, 1, k);
            if (b && b->linked_unit == o->linked_unit) actor = carrier_actor[k];
        }
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"plate_unit\":%d,\"food_unit\":%d,\"bites\":%d", oid, o->unit, o->linked_unit,
                 o->bites);
        emit("PLATE_FILLED", actor, "%s,\"plate_owner\":%d", detail, owner);
        observed(f, "SERVE", actor, "carrier", actor, cook_of_food(&previous, o->linked_unit), owner, detail);
    } else if (group == 3 && before->linked_unit >= 0 && o->linked_unit < 0) {
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"previous_unit\":%d", oid, before->linked_unit);
        emit("LINK_CLEARED", o->subtype - 0xc, "%s", detail);
    }
    if (group == 3 && before->state == 7 && o->state == 8) {
        const int owner = o->subtype - 0xc;
        actor = seat_hovering(&previous, o->unit);
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"plate_unit\":%d,\"food_unit\":%d,\"bites\":%d", oid, o->unit, o->linked_unit,
                 o->bites);
        observed(f, "EAT_REQUEST", actor, "hover_unit", actor, -1, owner, detail);
    }
    if (group == 3 && before->bites > o->bites && o->bites >= 0) {
        const int owner = o->subtype - 0xc;
        snprintf(detail, sizeof(detail), "\"oid\":%d,\"plate_seat\":%d,\"bites\":%d,\"previous\":%d", oid, owner, o->bites, before->bites);
        emit("PLATE_BITE", owner, "%s", detail);
        observed(f, "EAT", owner, "plate_owner", owner, -1, owner, detail);
    }
}

static void object_changes(const CookingCaptureFrame *f, int index, const CookingCaptureObject *b) {
    const CookingCaptureObject *o = &f->objects[index];
    char text[LINE_BYTES / 2];
    size_t n = 0;
#define CHANGED_INT(field)                                                                                                    \
    if (o->field != b->field && n < sizeof(text) - 64)                                                                        \
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s\"" #field "\":[%d,%d]", n ? "," : "", b->field, o->field);
    CHANGED_INT(state)
    CHANGED_INT(step)
    CHANGED_INT(item)
    CHANGED_INT(linked_unit)
    CHANGED_INT(level)
    CHANGED_INT(placer)
    CHANGED_INT(bites)
    CHANGED_INT(dishes)
    CHANGED_INT(target_unit)
#undef CHANGED_INT
    const int held = o->subtype >= FOOD_FIRST_SUBTYPE && o->state == 0;
    const int moved = fabsf(o->x - b->x) > 1.0f || fabsf(o->y - b->y) > 1.0f || fabsf(o->z - b->z) > 1.0f ||
                      fabsf(o->touch_x - b->touch_x) > 1.0f || fabsf(o->touch_y - b->touch_y) > 1.0f;
    if (moved && !held && n < sizeof(text) - 160)
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s\"pos\":[[%.1f,%.1f,%.1f],[%.1f,%.1f,%.1f]],\"touch\":[%.1f,%.1f]", n ? "," : "",
                              b->x, b->y, b->z, o->x, o->y, o->z, o->touch_x, o->touch_y);
    if (fabsf(o->quality - b->quality) > 0.0005f && n < sizeof(text) - 64)
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s\"quality\":[%.3f,%.3f]", n ? "," : "", b->quality, o->quality);
    if (!n) return;
    emit("OBJECT_STATE_CHANGED", -1, "\"object\":%d,\"oid\":%d,\"unit\":%d,\"group\":\"%s\",\"subtype\":%d,\"frames\":%d,\"changes\":{%s}",
         index, oid_now[index], o->unit, group_of(o->subtype), o->subtype, o->frames, text);
    object_transitions(f, index, b);
}

static int find_previous(const CookingCaptureObject *o) {
    for (int i = 0; have_previous && i < previous.object_count; ++i)
        if (previous.objects[i].address == o->address && previous.objects[i].unit == o->unit &&
            previous.objects[i].subtype == o->subtype)
            return i;
    return -1;
}

static void camp_changes(const CookingCaptureFrame *f) {
    const CookingCaptureFrame *p = &previous;
    if (!have_previous || f->paused != p->paused || f->phase != p->phase || f->state != p->state ||
        f->window_open != p->window_open)
        emit("CAMP_STATE", -1, "\"frames_left\":%d,\"paused\":%d,\"phase\":%d,\"state\":%d,\"window_open\":%d", f->frames_left,
             f->paused, f->phase, f->state, f->window_open);
    if (!have_previous || f->tutorial_step != p->tutorial_step)
        emit("TUTORIAL_CHANGED", -1, "\"step\":%d,\"previous\":%d,\"complete\":%d,\"window_open\":%d,\"paused\":%d",
             f->tutorial_step, have_previous ? p->tutorial_step : -1, f->tutorial_step == 0x13, f->window_open, f->paused);
    if (have_previous && f->score_total != p->score_total)
        emit("SCORE_CHANGED", -1, "\"total\":%d,\"delta\":%d", f->score_total, f->score_total - p->score_total);
    if (frame_now % TICK_FRAMES == 0) emit("TICK", -1, "\"frames_left\":%d,\"seconds_left\":%.2f", f->frames_left, f->frames_left / 60.0);
    int participants = !have_previous;
    for (int seat = 0; seat < COOKING_CAPTURE_SEATS && !participants; ++seat)
        participants = f->seats[seat].kind != p->seats[seat].kind || f->seats[seat].profile != p->seats[seat].profile;
    if (participants)
        for (int seat = 0; seat < COOKING_CAPTURE_SEATS; ++seat) {
            const CookingCaptureSeat *s = &f->seats[seat];
            emit("PARTICIPANT", -1, "\"participant_seat\":%d,\"kind\":\"%s\",\"class\":\"%s\",\"pid\":\"0x%llx\",\"cursor\":\"0x%llx\","
                 "\"driven\":%d,\"profile\":%d",
                 seat, kind_name(s->kind), class_name(s->klass), (unsigned long long)s->participant, (unsigned long long)s->cursor,
                 s->driven, s->driven ? s->profile : -1);
        }
}

static void input_sample(const CookingCaptureFrame *f, int seat) {
    const CookingCaptureSeat *s = &f->seats[seat], *p = &previous.seats[seat];
    const int confirm = s->kind == 2 && s->driven ? s->requested_button : (int)(s->actions_held >> 2 & 1u);
    confirm_held[seat] = confirm ? confirm_held[seat] + 1 : 0;
    const uint32_t down = have_previous ? s->buttons_held & ~p->buttons_held : 0, up = have_previous ? p->buttons_held & ~s->buttons_held : 0;
    const CookingCaptureObject *held = s->held_object >= 0 && s->held_object < f->object_count ? &f->objects[s->held_object] : NULL;
    emit("INPUT_SAMPLE", seat,
         "\"ownership\":\"%s\",\"raw\":[%.3f,%.3f,%.3f,%.3f],\"effective_velocity\":[%.3f,%.3f],\"requested\":[%.3f,%.3f,%d],\"consumed\":[%.3f,%.3f],"
         "\"axis_reads\":%u,\"pad_lookups\":%u,\"buttons\":\"0x%06x\",\"down\":\"0x%06x\",\"up\":\"0x%06x\",\"actions\":%u,\"source_actions\":%u,"
         "\"confirm_held_frames\":%d,\"confirm_button\":%d,\"latch\":%d,\"touch\":[%d,%d,%d],\"active\":%d,\"screen\":[%.2f,%.2f],"
         "\"world\":[%.2f,%.2f],\"touch_point\":[%.2f,%.2f],\"velocity\":[%.3f,%.3f],\"delta\":[%.2f,%.2f],\"hover_unit\":%d,"
         "\"expected_unit\":%d,\"action\":\"%s\",\"phase\":\"%s\",\"action_corr\":%u,\"held_unit\":%d,\"held_item\":%d,\"held_group\":\"%s\"",
         s->kind == 2 && s->driven ? "virtual pad (AI)" : s->kind == 1 ? "player pad" : "native", s->axes[0], s->axes[1], s->axes[2],
         s->axes[3], s->velocity_x, s->velocity_y, s->requested_x, s->requested_y, s->requested_button, s->consumed_x, s->consumed_y, s->axis_reads, s->pad_lookups,
         s->buttons_held, down, up, s->actions_held, s->actions_source, confirm_held[seat], s->confirm_button, s->press_latch, s->touch_state,
         s->touch_mode, s->tapped, s->active, s->screen_x, s->screen_y, s->world_x, s->world_y, s->unit_x, s->unit_y, s->velocity_x,
         s->velocity_y, have_previous ? s->unit_x - p->unit_x : 0.0f, have_previous ? s->unit_y - p->unit_y : 0.0f, s->hover_unit,
         s->expected_unit, s->action ? s->action : "-", s->phase ? s->phase : "-", s->action_corr, s->held_unit,
         held && s->held_unit >= 0 ? held->item : -1, held && s->held_unit >= 0 ? group_of(held->subtype) : "-");
}

static void seat_changes(const CookingCaptureFrame *f, int seat) {
    const CookingCaptureSeat *s = &f->seats[seat], *p = &previous.seats[seat];
    if (!s->kind) return;
    if (s->pad_valid && have_previous && p->pad_valid) {
        for (int i = 0; i < COOKING_CAPTURE_BUTTONS; ++i) {
            const int now = (int)(s->buttons_held >> i & 1u), was = (int)(p->buttons_held >> i & 1u);
            if (now && !was) {
                new_correlation(seat);
                ++presses[seat];
                button_since[seat][i] = frame_now;
                emit("BUTTON_DOWN", seat, "\"button\":%d,\"mask\":\"0x%06x\",\"actions\":%u,\"hover_unit\":%d", i, s->buttons_held,
                     s->actions_held, s->hover_unit);
            } else if (!now && was) {
                emit("BUTTON_UP", seat, "\"button\":%d,\"mask\":\"0x%06x\",\"held_frames\":%u,\"hover_unit\":%d", i, s->buttons_held,
                     frame_now - button_since[seat][i], s->hover_unit);
            }
        }
        static const char *const actions[] = {"0x01", "0x29", "0x2a"};
        for (int a = 0; a < 3; ++a) {
            const int now = (int)(s->actions_held >> a & 1u), was = (int)(p->actions_held >> a & 1u);
            if (now != was) emit(now ? "ACTION_DOWN" : "ACTION_UP", seat, "\"action\":\"%s\"", actions[a]);
        }
        int stick = 0;
        for (int i = 0; i < COOKING_CAPTURE_AXES; ++i) stick |= fabsf(s->axes[i] - p->axes[i]) > 0.02f;
        if (stick)
            emit("STICK", seat, "\"axis2\":%.3f,\"axis3\":%.3f,\"axis4\":%.3f,\"axis5\":%.3f", s->axes[0], s->axes[1], s->axes[2],
                 s->axes[3]);
    }
    const int moved = !have_previous || fabsf(s->screen_x - p->screen_x) > 0.01f || fabsf(s->screen_y - p->screen_y) > 0.01f;
    const int holding = s->buttons_held || s->actions_held || s->press_latch || s->requested_button;
    if (moved || (holding && frame_now - still_frame[seat] >= STILL_SAMPLE_FRAMES)) {
        still_frame[seat] = frame_now;
        emit(moved ? "CURSOR_MOVE" : "CURSOR_STILL", seat,
             "\"screen\":[%.2f,%.2f],\"previous\":[%.2f,%.2f],\"velocity\":[%.3f,%.3f],\"world\":[%.2f,%.2f],\"unit\":[%.2f,%.2f],"
             "\"active\":%d,\"touch_state\":%d,\"touch_mode\":%d,\"press_latch\":%d,\"tapped\":%d,\"held_unit\":%d,\"hover_unit\":%d",
             s->screen_x, s->screen_y, p->screen_x, p->screen_y, s->velocity_x, s->velocity_y, s->world_x, s->world_y, s->unit_x,
             s->unit_y, s->active, s->touch_state, s->touch_mode, s->press_latch, s->tapped, s->held_unit, s->hover_unit);
    }
    if (!have_previous || s->hover_unit != p->hover_unit) {
        char object[LINE_BYTES / 2] = "\"object\":-1";
        for (int i = 0; s->hover_unit >= 0 && i < f->object_count; ++i)
            if (f->objects[i].unit == s->hover_unit) object_json(&f->objects[i], i, oid_now[i], object, sizeof(object));
        emit("HOVER_CHANGED", seat, "\"hover_unit\":%d,\"previous_unit\":%d,\"cursor_unit\":[%.2f,%.2f],\"held_unit\":%d,%s",
             s->hover_unit, have_previous ? p->hover_unit : -1, s->unit_x, s->unit_y, s->held_unit, object);
    }
    if (!have_previous || s->held_unit != p->held_unit || s->held_iface != p->held_iface)
        emit("HELD_CHANGED", seat, "\"held_unit\":%d,\"previous_unit\":%d,\"held_iface\":\"0x%llx\",\"held_object\":%d", s->held_unit,
             have_previous ? p->held_unit : -1, (unsigned long long)s->held_iface, s->held_object);
    if (!have_previous || s->active != p->active)
        emit("CURSOR_ACTIVE", seat, "\"active\":%d,\"cursor\":\"0x%llx\",\"controller\":\"0x%llx\"", s->active,
             (unsigned long long)s->cursor, (unsigned long long)s->controller);
    if (s->cursor) input_sample(f, seat);
}

void cooking_capture_frame(const CookingCaptureFrame *f) {
    if (!file || !f) return;
    frame_now = f->frame;
    frames_left_now = f->frames_left;
    memcpy(context, f->seats, sizeof(context));
    have_context = 1;
    ++frames_seen;
    char text[LINE_BYTES / 2];
    int matched[COOKING_CAPTURE_OBJECTS] = {0};
    for (int i = 0; i < f->object_count && i < COOKING_CAPTURE_OBJECTS; ++i) {
        const int before = find_previous(&f->objects[i]);
        if (before >= 0) {
            oid_now[i] = oid_previous[before];
            matched[before] = 1;
        } else {
            oid_now[i] = ++next_oid;
        }
    }
    for (int i = 0; have_previous && i < previous.object_count; ++i) {
        if (matched[i]) continue;
        const CookingCaptureObject *o = &previous.objects[i];
        emit("OBJECT_REMOVED", -1, "\"oid\":%d,\"unit\":%d,\"address\":\"0x%llx\",\"group\":\"%s\",\"subtype\":%d,\"item\":%d,\"state\":%d",
             oid_previous[i], o->unit, (unsigned long long)o->address, group_of(o->subtype), o->subtype, o->item, o->state);
        for (int k = 0; k < PENDING_SEASONINGS; ++k)
            if (season_unit[k] >= 0 && season_unit[k] == o->unit) {
                char detail[200];
                snprintf(detail, sizeof(detail), "\"oid\":%d,\"unit\":%d,\"item\":%d,\"target_unit\":%d", oid_previous[i], o->unit, o->item,
                         season_target[k]);
                observed(f, "SEASONING_APPLIED", season_actor[k], "held_iface", season_actor[k], -1, -1, detail);
                season_unit[k] = -1;
            }
    }
    camp_changes(f);
    for (int i = 0; i < f->object_count && i < COOKING_CAPTURE_OBJECTS; ++i) {
        const int before = find_previous(&f->objects[i]);
        if (before < 0) {
            generation_of(f->objects[i].address, 1);
            object_json(&f->objects[i], i, oid_now[i], text, sizeof(text));
            emit("OBJECT_DISCOVERED", -1, "%s", text);
        } else {
            object_changes(f, i, &previous.objects[before]);
        }
    }
    for (int seat = 0; seat < COOKING_CAPTURE_SEATS; ++seat) seat_changes(f, seat);
    previous = *f;
    memcpy(oid_previous, oid_now, sizeof(oid_previous));
    have_previous = 1;
    if (frames_seen % FLUSH_FRAMES == 0) flush_buffer();
}

static int in_image(uint64_t address, uint64_t length) {
    const uint64_t base = (uint64_t)(uintptr_t)image;
    return image && address >= base && address + length <= base + image_size;
}

static int class_of(uint64_t vptr) {
    if (!image) return 0;
    if (vptr == (uint64_t)(uintptr_t)(image + CLASS_CAMPCMD + 0x10)) return CLASS_CAMPCMD;
    if (vptr == (uint64_t)(uintptr_t)(image + CLASS_CURSOR_REQUEST + 0x10)) return CLASS_CURSOR_REQUEST;
    if (vptr == (uint64_t)(uintptr_t)(image + CLASS_CURSOR_NOTIFY + 0x10)) return CLASS_CURSOR_NOTIFY;
    return 0;
}

/* Reads the name a message class's getter returns, following only `lea rax,[rip+d]; ret` inside the image. */
static void class_name_of(uint64_t vptr, char *out, size_t size) {
    snprintf(out, size, "UNKNOWN");
    if (!in_image(vptr + NAME_GETTER, 8)) return;
    const uint64_t getter = (uint64_t)(uintptr_t)image + u64_at(vptr + NAME_GETTER);
    const uint64_t function = in_image(getter, 8) ? getter : u64_at(vptr + NAME_GETTER);
    if (!in_image(function, 8)) return;
    const uint8_t *code = (const uint8_t *)(uintptr_t)function;
    if (code[0] != 0x48 || code[1] != 0x8d || code[2] != 0x05 || code[7] != 0xc3) return;
    int32_t disp;
    memcpy(&disp, code + 3, sizeof(disp));
    const uint64_t name = function + 7 + (int64_t)disp;
    if (!in_image(name, 1)) return;
    size_t n = 0;
    const uint64_t end = (uint64_t)(uintptr_t)image + image_size;
    for (uint64_t c = name; c < end && n + 1 < size; ++c) {
        const char ch = (char)u8_at(c);
        if (!ch) break;
        if (ch < 0x20 || ch > 0x7e) return;
        out[n++] = ch;
    }
    out[n] = 0;
}

/* The receiver is often an interface embedded in a camp object; it is resolved by containment, never dereferenced. */
static void receiver_of(uint64_t receiver, char *out, size_t size) {
    for (int i = 0; receiver && have_previous && i < previous.object_count; ++i) {
        const CookingCaptureObject *o = &previous.objects[i];
        if (receiver >= o->address && receiver < o->address + kClassBytes[group_index(o->subtype)]) {
            snprintf(out, size, "\"receiver_oid\":%d,\"receiver_unit\":%d,\"receiver_group\":\"%s\",\"receiver_offset\":%llu",
                     oid_previous[i], o->unit, group_of(o->subtype), (unsigned long long)(receiver - o->address));
            return;
        }
    }
    snprintf(out, size, "\"receiver_oid\":-1,\"receiver_unit\":-1,\"receiver_group\":\"none\",\"receiver_offset\":-1");
}

void cooking_capture_set_campcmd_observer(void (*observer)(int seat, int sub, int mode, int target)) {
    campcmd_observer = observer;
}

void cooking_capture_message(const char *site, uint64_t receiver, uint64_t message) {
    if (!message) return;
    const int type = i16_at(message + 0x10);
    const uint64_t vt = u64_at(message);
    const int klass = class_of(vt);
    if (klass == CLASS_CAMPCMD && campcmd_observer)
        campcmd_observer(i32_at(message + CAMPCMD_SEAT), u8_at(message + CAMPCMD_SUB), u8_at(message + CAMPCMD_MODE),
                         i16_at(message + CAMPCMD_TARGET));
    if (!file) return;
    const long long vt_offset = in_image(vt, 1) ? (long long)(vt - (uint64_t)(uintptr_t)image) : -1;
    char name[64], resolved[200];
    class_name_of(vt, name, sizeof(name));
    receiver_of(receiver, resolved, sizeof(resolved));
    ++messages;
    if (klass == CLASS_CAMPCMD) {
        const int seat = i32_at(message + CAMPCMD_SEAT);
        const int sub = u8_at(message + CAMPCMD_SUB);
        if (seat >= 0 && seat < COOKING_CAPTURE_SEATS && sub != 9 && sub != 10 && sub != 164) {
            last_campcmd_seat = seat;
            last_campcmd_sub = sub;
            last_campcmd_frame = frame_now;
        }
        emit("NATIVE_MESSAGE", seat >= 0 && seat < COOKING_CAPTURE_SEATS ? seat : -1,
             "\"site\":\"%s\",\"receiver\":\"0x%llx\",%s,\"type\":%d,\"class\":\"CAMPCMD\",\"class_name\":\"%s\",\"vtable\":%lld,"
             "\"size\":336,\"sub\":%u,\"flags\":%u,\"mask\":\"0x%x\",\"sender_seat\":%d,\"target_unit\":%d,\"mode\":%u,\"point\":[%.2f,%.2f]",
             site, (unsigned long long)receiver, resolved, type, name, vt_offset, sub, u8_at(message + CAMPCMD_FLAGS),
             (unsigned)i32_at(message + CAMPCMD_MASK), seat, i16_at(message + CAMPCMD_TARGET), u8_at(message + CAMPCMD_MODE),
             f32_at(message + CAMPCMD_X), f32_at(message + CAMPCMD_Y));
        return;
    }
    if (klass == CLASS_CURSOR_REQUEST || klass == CLASS_CURSOR_NOTIFY) {
        const int seat = i32_at(message + CURSOR_SEAT);
        emit("NATIVE_MESSAGE", seat >= 0 && seat < COOKING_CAPTURE_SEATS ? seat : -1,
             "\"site\":\"%s\",\"receiver\":\"0x%llx\",%s,\"type\":%d,\"class\":\"%s\",\"class_name\":\"%s\",\"vtable\":%lld,"
             "\"cursor_seat\":%d,\"unit\":%d",
             site, (unsigned long long)receiver, resolved, type,
             klass == CLASS_CURSOR_REQUEST ? "CURSOR_ON_OFF_REQUEST" : "CURSOR_ON_OFF_NOTIFY", name, vt_offset, seat,
             i16_at(message + CURSOR_UNIT));
        return;
    }
    emit("NATIVE_MESSAGE", -1, "\"site\":\"%s\",\"receiver\":\"0x%llx\",%s,\"type\":%d,\"class\":\"OTHER\",\"class_name\":\"%s\",\"vtable\":%lld",
         site, (unsigned long long)receiver, resolved, type, name, vt_offset);
}

void cooking_capture_event(const char *name, int seat, const char *fields) {
    if (!file) return;
    if (fields && *fields) emit(name, seat, "%s", fields);
    else emit(name, seat, NULL);
}

void cooking_capture_ai_event(int seat, const char *event, const char *fields) {
    if (!file || !event) return;
    char name[40];
    escape(event, name, sizeof(name));
    if (!strcmp(event, "BUTTON_PRESS_REQUESTED") && seat >= 0 && seat < COOKING_CAPTURE_SEATS) new_correlation(seat);
    if (fields && *fields) emit_line(name, seat, 1, "%s", fields);
    else emit_line(name, seat, 1, NULL);
}
