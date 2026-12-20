#include "advanced_camera.h"

#include "pass_points.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum {
    CAMERA_STAGE = 0x20,
    CAMERA_CENTRE = 0x70,
    CAMERA_BOUNDS = 0x88,
    CAMERA_RECT = 0x9c,
    CAMERA_ZOOM = 0xc4,
    CAMERA_ZOOM_CAP = 0xc8,
    CAMERA_LIMIT_LEFT = 0xe4,
    CAMERA_LIMIT_RIGHT = 0xe8,
    CAMERA_STAGE_LEFT = 0xec,
    CAMERA_STAGE_RIGHT = 0xf0,
    STAGE_VIEW = 0x74,
    STAGE_MAP = 0xb8,
    MAP_LAYERS = 0x368,
    LAYER_PARALLAX = 0x348,
    PASS_SIZE = 0xb30,
    PASS_VIEW = 0x140,
    PASS_VIEWPORT = 0x180,
    PASS_VIEW_PROJECTION = 0x1c0,
    PASS_FORWARD = 0x200,
    PASS_INVERSE = 0x240,
    PLAYFIELD_PASS = 0x10,
    POINTER_PASS = 0x28,
    FIXED_PASS_A = 0x2a,
    FIXED_PASS_B = 0x23,
    FIRST_SCREEN_PASS = 0x20,
    UNIT_ACTOR = 0x1e0,
    ACTOR_STATUS = 0x103,
    ACTOR_POSITION = 0x3f0,
    ACTOR_WORLD = 0x998,
    WORLD_DIRECTOR = 0x220,
    DIRECTOR_CONTROLLER = 0x9b8,
    CONTROLLER_OVERRIDES = 0xaf8,
    POINTER_X = 0x38, /* rbp-relative: the pointer converted into pass 0x28, about to become the fairy's draw position */
    POINTER_Y = 0x34,
    MAX_LOCAL = 4,
    STABLE_TICKS = 15,
    SAME_LOG_TICKS = 600,
};

/* The view build's canvas height: the game's view is 812 x 456 world units over max(0.1, zoom) (0x10ac0). */
static const float kCanvasHeight = 456.0f;
static const float kNoLimit = 1e6f;  /* the limits' sentinels are +-1e7 */
static const float kNoBound = 1e5f;  /* the region's "none" is +-1e5 */
/* The scripted overrides of the camera controller: its target (bit 0), second target (bit 1) and zoom (bit 2). */
static const uint32_t kScriptedMask = 0x7u;

static void load(void *to, const void *from, size_t bytes) {
    memcpy(to, from, bytes);
}

static uint64_t pointer_at(uint64_t address) {
    uint64_t value;
    load(&value, (const void *)(uintptr_t)address, sizeof(value));
    return value;
}

static int plausible(uint64_t address) {
    return address >= 0x10000 && address < 0x800000000000ull && (address & 7) == 0;
}

static float clampf(float value, float lo, float hi) {
    return value < lo ? lo : value > hi ? hi : value;
}

int advanced_camera_read_view(const uint8_t *camera, AdvancedCameraView *view) {
    if (!camera || !view) return 0;
    float rect[4], bounds[4];
    load(&view->centre, camera + CAMERA_CENTRE, sizeof(view->centre));
    load(rect, camera + CAMERA_RECT, sizeof(rect));
    load(bounds, camera + CAMERA_BOUNDS, sizeof(bounds));
    load(&view->limit_left, camera + CAMERA_LIMIT_LEFT, 4);
    load(&view->limit_right, camera + CAMERA_LIMIT_RIGHT, 4);
    load(&view->stage_left, camera + CAMERA_STAGE_LEFT, 4);
    load(&view->stage_right, camera + CAMERA_STAGE_RIGHT, 4);
    load(&view->zoom, camera + CAMERA_ZOOM, 4);
    load(&view->zoom_cap, camera + CAMERA_ZOOM_CAP, 4);
    view->left = rect[0];
    view->top = rect[1];
    view->right = rect[2];
    view->bottom = rect[3];
    view->bound_left = bounds[0];
    view->bound_top = bounds[1];
    view->bound_right = bounds[2];
    view->bound_bottom = bounds[3];
    return isfinite(view->centre.x) && isfinite(view->centre.y) && isfinite(view->left) && isfinite(view->top) &&
           isfinite(view->right) && isfinite(view->bottom) && view->right > view->left && view->bottom > view->top;
}

float advanced_camera_reference_height(const AdvancedCameraView *view) {
    if (!view) return 0.0f;
    if (isfinite(view->zoom_cap) && view->zoom_cap >= 0.1f && view->zoom_cap <= 10.0f) return kCanvasHeight / view->zoom_cap;
    if (isfinite(view->zoom) && view->zoom >= 0.1f && view->zoom <= 10.0f) return kCanvasHeight / view->zoom;
    return 0.0f;
}

static int valid_range(int32_t left, int32_t right) {
    return fabsf((float)left) < kNoLimit && fabsf((float)right) < kNoLimit && right > left;
}

/* The horizontal range the stage has art for: the whole stage's extent, which holds the current region's limits; the
 * limits alone when the stage has no regions. 0 when neither is known. */
static int stage_range(const AdvancedCameraView *view, float *left, float *right) {
    const int stage = valid_range(view->stage_left, view->stage_right);
    const int limits = valid_range(view->limit_left, view->limit_right);
    if (!stage && !limits) return 0;
    *left = stage ? (float)view->stage_left : (float)view->limit_left;
    *right = stage ? (float)view->stage_right : (float)view->limit_right;
    if (stage && limits) {
        *left = fminf(*left, (float)view->limit_left);
        *right = fmaxf(*right, (float)view->limit_right);
    }
    return 1;
}

static int bounded(const AdvancedCameraView *view) {
    return isfinite(view->bound_top) && isfinite(view->bound_bottom) && fabsf(view->bound_top) < kNoBound &&
           fabsf(view->bound_bottom) < kNoBound && view->bound_bottom > view->bound_top;
}

static float aspect_of(const AdvancedCameraView *view) {
    return (view->right - view->left) / (view->bottom - view->top);
}

int advanced_camera_fixed_screen(const AdvancedCameraView *view) {
    float left, right;
    return view && stage_range(view, &left, &right) && right - left <= view->right - view->left + 2.0f;
}

AdvancedCameraShot advanced_camera_fit(const AdvancedCameraView *view, AdvancedCameraShot wanted) {
    const float native_width = view->right - view->left, native_height = view->bottom - view->top;
    const float aspect = aspect_of(view);
    AdvancedCameraShot shot = wanted;
    if (!isfinite(shot.height) || shot.height <= 0.0f) shot.height = native_height;
    if (!isfinite(shot.x)) shot.x = view->centre.x;
    if (!isfinite(shot.y)) shot.y = view->centre.y;
    float left, right;
    if (stage_range(view, &left, &right)) {
        const float span = right - left;
        const float widest = fmaxf(span, native_width);
        if (shot.height * aspect > widest) shot.height = widest / aspect;
        const float half = shot.height * aspect * 0.5f;
        if (2.0f * half <= span) shot.x = clampf(shot.x, left + half, right - half);
        else shot.x = clampf(shot.x, view->left + half, view->right - half);
    }
    if (bounded(view)) {
        if (shot.height >= view->bound_bottom - view->bound_top)
            shot.y = (view->bound_top + view->bound_bottom) * 0.5f;
        else
            shot.y = clampf(shot.y, view->bound_top + shot.height * 0.5f, view->bound_bottom - shot.height * 0.5f);
    }
    return shot;
}

AdvancedCameraRows advanced_camera_grow(const AdvancedCameraView *view, AdvancedCameraShot shot, float growth) {
    const float half = shot.height * 0.5f, tall = shot.height * growth, reach = (tall - shot.height) * 0.5f;
    AdvancedCameraRows rows = {0.0f, shot.y - half, shot.y + half};
    if (!(growth > 1.0f) || !bounded(view)) return rows;
    const float top = view->bound_top, bottom = view->bound_bottom;
    const float centre =
        tall >= bottom - top ? (top + bottom) * 0.5f : clampf(shot.y, top + tall * 0.5f, bottom - tall * 0.5f);
    rows.rise = clampf(centre - shot.y, -reach, reach);
    rows.top = fminf(rows.top, top);
    rows.bottom = fmaxf(rows.bottom, bottom);
    return rows;
}

typedef struct {
    float dead, rate, lag;
} Easing;

static float ease_axis(float current, float target, Easing easing) {
    float delta = target - current;
    if (fabsf(delta) > easing.lag) {
        current = target - copysignf(easing.lag, delta);
        delta = target - current;
    }
    const float magnitude = fabsf(delta);
    if (magnitude <= easing.dead) return current;
    return current + copysignf((magnitude - easing.dead) * easing.rate, delta);
}

static AdvancedCameraShot ease_with(AdvancedCameraShot current, AdvancedCameraShot target, float width_per_height,
                                    float centre_dead, float height_dead, float rate_scale) {
    if (!isfinite(current.x) || !isfinite(current.y) || !(current.height > 0.0f)) return target;
    const float width = current.height * width_per_height;
    const Easing x = {centre_dead * width, 0.12f * rate_scale, 0.35f * width};
    const Easing y = {centre_dead * 1.6f * current.height, 0.10f * rate_scale, 0.30f * current.height};
    const Easing scale = {height_dead, 0.06f * rate_scale, 1.0f};
    AdvancedCameraShot next;
    next.x = ease_axis(current.x, target.x, x);
    next.y = ease_axis(current.y, target.y, y);
    next.height = current.height * expf(ease_axis(0.0f, logf(target.height / current.height), scale));
    return next;
}

AdvancedCameraShot advanced_camera_ease(AdvancedCameraShot current, AdvancedCameraShot target, float width_per_height) {
    return ease_with(current, target, width_per_height, 0.025f, 0.03f, 1.0f);
}

void advanced_camera_pre_translate(float m[16], float tx, float ty) {
    for (int c = 0; c < 4; ++c) m[12 + c] += tx * m[c] + ty * m[4 + c];
}

void advanced_camera_post_scale(float m[16], float scale, float cx, float cy) {
    for (int r = 0; r < 4; ++r) {
        const float w = m[4 * r + 3];
        m[4 * r + 0] = (m[4 * r + 0] - w * cx) * scale + w * cx;
        m[4 * r + 1] = (m[4 * r + 1] - w * cy) * scale + w * cy;
    }
}

void advanced_camera_pre_scale(float m[16], float scale, float cx, float cy) {
    const float kx = cx * (1.0f - scale), ky = cy * (1.0f - scale);
    for (int c = 0; c < 4; ++c) {
        m[12 + c] += kx * m[c] + ky * m[4 + c];
        m[c] *= scale;
        m[4 + c] *= scale;
    }
}

void advanced_camera_post_translate(float m[16], float tx, float ty) {
    for (int r = 0; r < 4; ++r) {
        m[4 * r + 0] += m[4 * r + 3] * tx;
        m[4 * r + 1] += m[4 * r + 3] * ty;
    }
}

int advanced_camera_transform_identity(const AdvancedCameraTransform *transform) {
    return !transform || (fabsf(transform->offset.x) < 1e-3f && fabsf(transform->offset.y) < 1e-3f &&
                          fabsf(transform->scale - 1.0f) < 1e-5f);
}

static void moved(uint8_t *set, size_t offset, float tx, float ty, float scale, float cx, float cy) {
    float m[16];
    load(m, set + offset, sizeof(m));
    advanced_camera_pre_translate(m, tx, ty);
    advanced_camera_post_scale(m, scale, cx, cy);
    memcpy(set + offset, m, sizeof(m));
}

void advanced_camera_apply_set(uint8_t *set, const AdvancedCameraTransform *transform, float parallax_x, float parallax_y) {
    if (!set || advanced_camera_transform_identity(transform) || !(transform->scale > 0.0f)) return;
    /* A camera further by d sees the world point p where it saw p - d; the view and clip origins are the view's centre
     * because the pass projections are centred orthographic canvases. */
    const float tx = -transform->offset.x * parallax_x, ty = -transform->offset.y * parallax_y;
    float viewport[16];
    load(viewport, set + PASS_VIEWPORT, sizeof(viewport));
    moved(set, PASS_VIEW, tx, ty, transform->scale, 0.0f, 0.0f);
    moved(set, PASS_VIEW_PROJECTION, tx, ty, transform->scale, 0.0f, 0.0f);
    moved(set, PASS_FORWARD, tx, ty, transform->scale, viewport[12], viewport[13]);
    float inverse[16];
    load(inverse, set + PASS_INVERSE, sizeof(inverse));
    advanced_camera_pre_scale(inverse, 1.0f / transform->scale, viewport[12], viewport[13]);
    advanced_camera_post_translate(inverse, -tx, -ty);
    memcpy(set + PASS_INVERSE, inverse, sizeof(inverse));
}

void advanced_camera_apply_view_projection(float m[16], const AdvancedCameraTransform *transform, float parallax_x,
                                           float parallax_y) {
    if (advanced_camera_transform_identity(transform) || !(transform->scale > 0.0f)) return;
    advanced_camera_pre_translate(m, -transform->offset.x * parallax_x, -transform->offset.y * parallax_y);
    advanced_camera_post_scale(m, transform->scale, 0.0f, 0.0f);
}

static AdvancedCameraPoint through(const float m[16], float x, float y) {
    const AdvancedCameraPoint p = {x * m[0] + y * m[4] + m[12], x * m[1] + y * m[5] + m[13]};
    return p;
}

AdvancedCameraAffine advanced_camera_pointer_affine(const AdvancedCameraTransform *transform, float parallax_x,
                                                    float parallax_y, const float field_forward[16],
                                                    const float field_viewport[16], const float screen_forward[16],
                                                    const float screen_inverse[16]) {
    AdvancedCameraAffine affine = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    if (advanced_camera_transform_identity(transform) || !(transform->scale > 0.0f)) return affine;
    const float tx = -transform->offset.x * parallax_x, ty = -transform->offset.y * parallax_y;
    const float shift_x = tx * field_forward[0] + ty * field_forward[4], shift_y = tx * field_forward[1] + ty * field_forward[5];
    const float cx = field_viewport[12], cy = field_viewport[13], k = transform->scale;
    AdvancedCameraPoint out[3];
    static const float probes[3][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
    for (int i = 0; i < 3; ++i) {
        AdvancedCameraPoint window = through(screen_forward, probes[i][0], probes[i][1]);
        window.x = (window.x + shift_x - cx) * k + cx;
        window.y = (window.y + shift_y - cy) * k + cy;
        out[i] = through(screen_inverse, window.x, window.y);
    }
    affine.a = out[1].x - out[0].x;
    affine.b = out[1].y - out[0].y;
    affine.c = out[2].x - out[0].x;
    affine.d = out[2].y - out[0].y;
    affine.e = out[0].x;
    affine.f = out[0].y;
    if (!isfinite(affine.a) || !isfinite(affine.b) || !isfinite(affine.c) || !isfinite(affine.d) || !isfinite(affine.e) ||
        !isfinite(affine.f)) {
        const AdvancedCameraAffine identity = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
        return identity;
    }
    return affine;
}

const char *advanced_camera_reason_name(AdvancedCameraReason reason) {
    switch (reason) {
    case ADVANCED_CAMERA_ACTIVE: return "active";
    case ADVANCED_CAMERA_DEFAULTS: return "original settings";
    case ADVANCED_CAMERA_NO_VIEW: return "no gameplay view";
    case ADVANCED_CAMERA_FIXED_SCREEN: return "fixed screen";
    case ADVANCED_CAMERA_SCRIPTED: return "scripted camera";
    case ADVANCED_CAMERA_REASON_COUNT: break;
    }
    return "unknown";
}

/* ---- per tick ---- */

static int (*g_mode_source)(void);
static int (*g_zoom_source)(void);
static uint64_t g_controller_vtable;

static struct {
    int view_known;
    AdvancedCameraView view;
    uint64_t stage;
    float parallax[ADVANCED_CAMERA_PASSES][2];
    uint64_t parallax_known;
    int locals;
    unsigned local_slots;
    AdvancedCameraPoint local[MAX_LOCAL]; /* x and the follow point's y + z */
    float local_y[MAX_LOCAL], local_z[MAX_LOCAL];
    int controller_known;
    uint32_t overrides;
    /* across ticks */
    int have_shot;
    AdvancedCameraShot shot;
    int have_last;
    AdvancedCameraView last_view;
    uint64_t last_stage;
    int vertical_known;
    float height_z, anchor_y;
    AdvancedCameraTransform transform;
    AdvancedCameraReason reason;
    int fit_limited;
    int mode, zoom;
    float growth, rise, rows_top, rows_bottom;
    int rows_open, rise_known;
    /* logging */
    int logged_mode, logged_zoom, settings_logged;
    AdvancedCameraReason logged_reason, pending_reason;
    int logged_limited, pending_limited;
    unsigned pending_ticks, ticks, last_log[ADVANCED_CAMERA_REASON_COUNT];
} state;

/* The pointer's draw may run on another thread than the commit: a sequence-checked copy of the six floats' bits. */
static struct {
    unsigned sequence;
    uint32_t bits[6];
} g_pointer;

static void publish_pointer(AdvancedCameraAffine affine) {
    uint32_t bits[6];
    memcpy(bits, &affine, sizeof(bits));
    __atomic_add_fetch(&g_pointer.sequence, 1, __ATOMIC_ACQ_REL);
    for (int i = 0; i < 6; ++i) __atomic_store_n(&g_pointer.bits[i], bits[i], __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_pointer.sequence, 1, __ATOMIC_ACQ_REL);
}

AdvancedCameraAffine advanced_camera_pointer_mapping(void) {
    AdvancedCameraAffine affine = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    for (int attempt = 0; attempt < 4; ++attempt) {
        const unsigned before = __atomic_load_n(&g_pointer.sequence, __ATOMIC_ACQUIRE);
        if (before & 1u) continue;
        uint32_t bits[6];
        for (int i = 0; i < 6; ++i) bits[i] = __atomic_load_n(&g_pointer.bits[i], __ATOMIC_RELAXED);
        if (__atomic_load_n(&g_pointer.sequence, __ATOMIC_ACQUIRE) != before) continue;
        memcpy(&affine, bits, sizeof(bits));
        return affine;
    }
    return affine;
}

void advanced_camera_reset(void) {
    memset(&state, 0, sizeof(state));
    state.transform.scale = 1.0f;
    state.reason = state.logged_reason = state.pending_reason = ADVANCED_CAMERA_DEFAULTS;
    state.logged_mode = state.logged_zoom = -1;
    const AdvancedCameraAffine identity = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    publish_pointer(identity);
}

void advanced_camera_set_settings_source(int (*mode)(void), int (*zoom)(void)) {
    g_mode_source = mode;
    g_zoom_source = zoom;
}

void advanced_camera_set_controller_vtable(uint64_t vtable) {
    __atomic_store_n(&g_controller_vtable, vtable, __ATOMIC_RELEASE);
}

void advanced_camera_observe_camera(const uint8_t *camera) {
    if (!camera || !plausible((uint64_t)(uintptr_t)camera)) return;
    const uint64_t stage = pointer_at((uint64_t)(uintptr_t)camera + CAMERA_STAGE);
    if (!plausible(stage)) return;
    int32_t view = -1;
    load(&view, (const void *)(uintptr_t)(stage + STAGE_VIEW), sizeof(view));
    if (view != 0 || !advanced_camera_read_view(camera, &state.view)) return;
    state.view_known = 1;
    state.stage = stage;
    state.parallax_known = 0;
    static const uint32_t fixed[] = {FIXED_PASS_A, FIXED_PASS_B};
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); ++i) {
        state.parallax[fixed[i]][0] = state.parallax[fixed[i]][1] = 1.0f;
        state.parallax_known |= 1ull << fixed[i];
    }
    const uint64_t map = pointer_at(stage + STAGE_MAP);
    if (!plausible(map)) return;
    const uint64_t begin = pointer_at(map + MAP_LAYERS), end = pointer_at(map + MAP_LAYERS + 8);
    if (!plausible(begin) || end < begin) return;
    /* Stage layer i draws in pass i + 1 (the view build's 0x7d670); passes 0x20 on are screen-canvas or fixed passes. */
    for (uint64_t i = 0; i < (end - begin) / 8 && i + 1 < FIRST_SCREEN_PASS; ++i) {
        const uint64_t layer = pointer_at(begin + i * 8);
        if (!plausible(layer)) continue;
        load(state.parallax[i + 1], (const void *)(uintptr_t)(layer + LAYER_PARALLAX), sizeof(state.parallax[0]));
        if (isfinite(state.parallax[i + 1][0]) && isfinite(state.parallax[i + 1][1])) state.parallax_known |= 1ull << (i + 1);
    }
}

static uint64_t live_actor(uint64_t unit) {
    if (!plausible(unit)) return 0;
    const uint64_t actor = pointer_at(unit + UNIT_ACTOR);
    if (!plausible(actor)) return 0;
    int8_t status;
    load(&status, (const void *)(uintptr_t)(actor + ACTOR_STATUS), 1);
    /* Alive above 0x82, as the camera controller's own player loop tests it. */
    if (status <= (int8_t)0x82) return 0;
    float position[3];
    load(position, (const void *)(uintptr_t)(actor + ACTOR_POSITION), sizeof(position));
    for (int i = 0; i < 3; ++i)
        if (!isfinite(position[i]) || fabsf(position[i]) >= kNoLimit) return 0;
    return actor;
}

static uint64_t controller_of(uint64_t actor) {
    const uint64_t vtable = __atomic_load_n(&g_controller_vtable, __ATOMIC_ACQUIRE);
    if (!vtable) return 0;
    const uint64_t world = pointer_at(actor + ACTOR_WORLD);
    const uint64_t director = plausible(world) ? pointer_at(world + WORLD_DIRECTOR) : 0;
    const uint64_t controller = plausible(director) ? pointer_at(director + DIRECTOR_CONTROLLER) : 0;
    return plausible(controller) && pointer_at(controller) == vtable ? controller : 0;
}

void advanced_camera_observe_unit(uint64_t unit, int slot, int kind) {
    if (slot < 0 || slot >= MAX_LOCAL) return;
    const uint64_t actor = live_actor(unit);
    if (!actor) return;
    if (!state.controller_known) {
        const uint64_t controller = controller_of(actor);
        if (controller) {
            load(&state.overrides, (const void *)(uintptr_t)(controller + CONTROLLER_OVERRIDES), sizeof(state.overrides));
            state.controller_known = 1;
        }
    }
    if (kind != 1 || (state.local_slots & (1u << slot))) return;
    float position[3];
    load(position, (const void *)(uintptr_t)(actor + ACTOR_POSITION), sizeof(position));
    state.local_slots |= 1u << slot;
    const int i = state.locals++;
    /* The camera follows (x, y + z): the controller's follow step projects an actor that way (0x4a480). */
    state.local[i].x = position[0];
    state.local[i].y = position[1] + position[2];
    state.local_y[i] = position[1];
    state.local_z[i] = position[2];
}

static int read_setting(int (*source)(void)) {
    return source ? source() : 0;
}

/* A cut: the game's camera jumped, changed stage or changed its zoom at once. */
static int cut(void) {
    if (!state.have_last || state.stage != state.last_stage) return 1;
    const AdvancedCameraView *now = &state.view, *then = &state.last_view;
    const float width = then->right - then->left, height = then->bottom - then->top;
    const float ratio = (now->bottom - now->top) / height;
    return fabsf(now->centre.x - then->centre.x) > width * 0.5f || fabsf(now->centre.y - then->centre.y) > height * 0.5f ||
           ratio > 1.35f || ratio < 1.0f / 1.35f;
}

/* The vertical follow target: the height (z) enters slowly and a dead zone keeps jumps out. */
static float vertical_target(int reset) {
    if (reset || !state.vertical_known) {
        state.height_z = state.local_z[0];
        state.anchor_y = state.view.centre.y;
        state.vertical_known = 1;
    }
    state.height_z += (state.local_z[0] - state.height_z) * 0.05f;
    const float follow = state.local_y[0] + state.height_z;
    const float dead = (state.view.bottom - state.view.top) * 0.12f;
    if (follow > state.anchor_y + dead) state.anchor_y = follow - dead;
    else if (follow < state.anchor_y - dead) state.anchor_y = follow + dead;
    return state.anchor_y;
}

/* With a closer view than the game's, the local players stay inside it when they fit. */
static AdvancedCameraShot keep_locals(AdvancedCameraShot shot, float aspect) {
    if (state.locals <= 0) return shot;
    const float width = shot.height * aspect, margin_x = width * 0.12f, margin_y = shot.height * 0.15f;
    float x0 = state.local[0].x, x1 = x0, y0 = state.local[0].y, y1 = y0;
    for (int i = 1; i < state.locals; ++i) {
        x0 = fminf(x0, state.local[i].x), x1 = fmaxf(x1, state.local[i].x);
        y0 = fminf(y0, state.local[i].y), y1 = fmaxf(y1, state.local[i].y);
    }
    if (x1 - x0 + 2.0f * margin_x <= width) shot.x = clampf(shot.x, x1 + margin_x - width * 0.5f, x0 - margin_x + width * 0.5f);
    if (y1 - y0 + 2.0f * margin_y <= shot.height)
        shot.y = clampf(shot.y, y1 + margin_y - shot.height * 0.5f, y0 - margin_y + shot.height * 0.5f);
    return shot;
}

static void log_settings(void) {
    if (state.settings_logged && state.mode == state.logged_mode && state.zoom == state.logged_zoom) return;
    state.settings_logged = 1;
    state.logged_mode = state.mode;
    state.logged_zoom = state.zoom;
    printf("Advanced Camera: camera mode %s, camera zoom %s\n", advanced_camera_mode_label(state.mode),
           advanced_camera_zoom_label(state.zoom));
}

/* A change of what is shown, once it held STABLE_TICKS, and the same one at most every SAME_LOG_TICKS. */
static void log_reason(void) {
    if (state.reason != state.pending_reason || state.fit_limited != state.pending_limited) {
        state.pending_reason = state.reason;
        state.pending_limited = state.fit_limited;
        state.pending_ticks = 0;
    }
    if (++state.pending_ticks != STABLE_TICKS) return;
    if (state.pending_reason == state.logged_reason && state.pending_limited == state.logged_limited) return;
    state.logged_reason = state.pending_reason;
    state.logged_limited = state.pending_limited;
    if (state.pending_reason == ADVANCED_CAMERA_DEFAULTS) return;
    unsigned *last = &state.last_log[state.pending_reason];
    if (*last && state.ticks - *last < SAME_LOG_TICKS) return;
    *last = state.ticks ? state.ticks : 1;
    if (state.pending_reason == ADVANCED_CAMERA_ACTIVE)
        printf("Advanced Camera: active%s\n", state.pending_limited ? ", zoom held by the stage's limits" : "");
    else
        printf("Advanced Camera: original camera shown (%s)\n", advanced_camera_reason_name(state.pending_reason));
}

static void clear_tick(void) {
    state.view_known = 0;
    state.locals = 0;
    state.local_slots = 0;
    state.controller_known = 0;
    state.overrides = 0;
}

/* The game's own camera this tick. Under the default settings the next active tick eases in from it; after a missing
 * view or a fixed screen it starts at its target. */
static void settle_identity(AdvancedCameraReason reason) {
    state.reason = reason;
    state.transform.offset.x = state.transform.offset.y = 0.0f;
    state.transform.scale = 1.0f;
    state.fit_limited = 0;
    state.vertical_known = 0;
    state.have_shot = reason == ADVANCED_CAMERA_DEFAULTS && state.view_known;
    if (state.have_shot) {
        const AdvancedCameraShot native = {state.view.centre.x, state.view.centre.y, state.view.bottom - state.view.top};
        state.shot = native;
    }
}

void advanced_camera_shape(float growth, int playfield, int map) {
    state.growth = growth;
    state.rows_open =
        growth > 1.0f && state.view_known && !map && (playfield || !advanced_camera_fixed_screen(&state.view));
}

/* The taller view's centre on top of the settled shot, eased where the region's height steps. */
static void settle_rows(int jumped) {
    if (!state.rows_open) {
        state.rise_known = 0;
        return;
    }
    const AdvancedCameraView *view = &state.view;
    const AdvancedCameraShot shot = {view->centre.x + state.transform.offset.x, view->centre.y + state.transform.offset.y,
                                     (view->bottom - view->top) / state.transform.scale};
    const AdvancedCameraRows rows = advanced_camera_grow(view, shot, state.growth);
    const float tall = shot.height * state.growth, reach = (tall - shot.height) * 0.5f;
    if (jumped || !state.rise_known || fabsf(rows.rise - state.rise) < 0.5f) state.rise = rows.rise;
    else state.rise += (rows.rise - state.rise) * 0.2f;
    state.rise = clampf(state.rise, -reach, reach);
    state.rise_known = 1;
    state.transform.offset.y += state.rise;
    const float centre = shot.y + state.rise;
    state.rows_top = clampf(0.5f + (rows.top - centre) / tall, 0.0f, 1.0f);
    state.rows_bottom = clampf(0.5f + (rows.bottom - centre) / tall, 0.0f, 1.0f);
}

int advanced_camera_rows(float *top, float *bottom) {
    if (!state.rows_open) return 0;
    if (top) *top = state.rows_top;
    if (bottom) *bottom = state.rows_bottom;
    return 1;
}

void advanced_camera_settle(void) {
    const int moved_at_once = !state.view_known || cut();
    ++state.ticks;
    state.mode = advanced_camera_mode_or_default(read_setting(g_mode_source));
    state.zoom = advanced_camera_zoom_or_default(read_setting(g_zoom_source));
    log_settings();
    const int defaults = state.mode == ADVANCED_CAMERA_ORIGINAL && state.zoom == ADVANCED_CAMERA_ZOOM_DYNAMIC;
    const int scripted = state.controller_known && (state.overrides & kScriptedMask) != 0;
    if (defaults) settle_identity(ADVANCED_CAMERA_DEFAULTS);
    else if (!state.view_known) settle_identity(ADVANCED_CAMERA_NO_VIEW);
    else if (advanced_camera_fixed_screen(&state.view)) settle_identity(ADVANCED_CAMERA_FIXED_SCREEN);
    else {
        const AdvancedCameraView *view = &state.view;
        const float native_height = view->bottom - view->top, aspect = aspect_of(view);
        const int jumped = cut();
        AdvancedCameraShot target = {view->centre.x, view->centre.y, native_height};
        if (!scripted) {
            const float scale = advanced_camera_zoom_scale(state.zoom), reference = advanced_camera_reference_height(view);
            if (scale > 0.0f && reference > 0.0f) target.height = reference / scale;
            if (state.mode == ADVANCED_CAMERA_FOLLOW_PLAYER && state.locals == 1) {
                target.x = state.local[0].x;
                target.y = vertical_target(jumped);
            } else {
                state.vertical_known = 0;
            }
        }
        AdvancedCameraShot shot = target;
        if (state.have_shot && !jumped) {
            if (state.mode == ADVANCED_CAMERA_ORIGINAL && !scripted) {
                shot = ease_with(state.shot, target, aspect, 0.0f, 0.0f, 1.5f);
                shot.x = target.x;
                shot.y = target.y;
            } else {
                const float height_dead = state.zoom == ADVANCED_CAMERA_ZOOM_DYNAMIC ? 0.03f : 0.0f;
                shot = ease_with(state.shot, target, aspect, scripted ? 0.0f : 0.025f, height_dead, scripted ? 3.0f : 1.0f);
            }
        }
        if (!scripted && shot.height < native_height) shot = keep_locals(shot, aspect);
        const AdvancedCameraShot fitted = advanced_camera_fit(view, shot);
        state.fit_limited = fitted.height < shot.height - 0.5f;
        state.shot = fitted;
        state.have_shot = 1;
        state.reason = scripted ? ADVANCED_CAMERA_SCRIPTED : ADVANCED_CAMERA_ACTIVE;
        state.transform.offset.x = fitted.x - view->centre.x;
        state.transform.offset.y = fitted.y - view->centre.y;
        state.transform.scale = native_height / fitted.height;
    }
    settle_rows(moved_at_once);
    if (state.view_known) {
        state.last_view = state.view;
        state.last_stage = state.stage;
        state.have_last = 1;
    } else {
        state.have_last = 0;
    }
    log_reason();
    clear_tick();
}

int advanced_camera_pass_parallax(uint32_t id, float *parallax_x, float *parallax_y) {
    if (id >= ADVANCED_CAMERA_PASSES || !(state.parallax_known & (1ull << id))) return 0;
    if (parallax_x) *parallax_x = state.parallax[id][0];
    if (parallax_y) *parallax_y = state.parallax[id][1];
    return 1;
}

int advanced_camera_commit(uint8_t *set, uint32_t id) {
    float px, py;
    if (!set || advanced_camera_transform_identity(&state.transform) || !advanced_camera_pass_parallax(id, &px, &py))
        return 0;
    advanced_camera_apply_set(set, &state.transform, px, py);
    return 1;
}

void advanced_camera_observe_bank(const uint8_t *passes) {
    AdvancedCameraAffine affine = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    float px = 1.0f, py = 1.0f;
    if (passes && !advanced_camera_transform_identity(&state.transform)) {
        advanced_camera_pass_parallax(PLAYFIELD_PASS, &px, &py);
        float field_forward[16], field_viewport[16], screen_forward[16], screen_inverse[16];
        load(field_forward, passes + PLAYFIELD_PASS * PASS_SIZE + PASS_FORWARD, sizeof(field_forward));
        load(field_viewport, passes + PLAYFIELD_PASS * PASS_SIZE + PASS_VIEWPORT, sizeof(field_viewport));
        load(screen_forward, passes + POINTER_PASS * PASS_SIZE + PASS_FORWARD, sizeof(screen_forward));
        load(screen_inverse, passes + POINTER_PASS * PASS_SIZE + PASS_INVERSE, sizeof(screen_inverse));
        affine = advanced_camera_pointer_affine(&state.transform, px, py, field_forward, field_viewport, screen_forward,
                                                screen_inverse);
    }
    publish_pointer(affine);
    PassPointsFrame points = {passes, state.transform, state.growth, state.growth > 1.0f && !state.rows_open,
                              state.parallax_known, {{0.0f, 0.0f}}};
    memcpy(points.parallax, state.parallax, sizeof(points.parallax));
    pass_points_publish(&points);
}

const AdvancedCameraTransform *advanced_camera_transform(void) {
    return &state.transform;
}

int advanced_camera_presented(float *centre_x, float *width) {
    if (!state.have_last || advanced_camera_transform_identity(&state.transform)) return 0;
    if (centre_x) *centre_x = state.last_view.centre.x + state.transform.offset.x;
    if (width) *width = (state.last_view.right - state.last_view.left) / state.transform.scale;
    return 1;
}

int advanced_camera_present_view_projection(uint32_t id, float matrix[16]) {
    float px, py;
    if (!matrix || advanced_camera_transform_identity(&state.transform) || !advanced_camera_pass_parallax(id, &px, &py))
        return 0;
    advanced_camera_apply_view_projection(matrix, &state.transform, px, py);
    return 1;
}

AdvancedCameraReason advanced_camera_reason(void) {
    return state.reason;
}

/* ---- the camera controller ---- */

static int image_slot(const uint8_t *image, uint64_t size, uint64_t at, uint64_t *offset) {
    if (at > size || size - at < 8) return 0;
    uint64_t value;
    load(&value, image + at, sizeof(value));
    const uint64_t base = (uint64_t)(uintptr_t)image;
    if (value >= base && value - base < size) value -= base;
    if (value >= size) return 0;
    *offset = value;
    return 1;
}

static unsigned occurrences(const uint8_t *image, uint64_t size, uint64_t from, uint64_t span, const uint8_t *bytes,
                            size_t length) {
    unsigned found = 0;
    for (uint64_t at = from; at + length <= size && at < from + span; ++at) found += memcmp(image + at, bytes, length) == 0;
    return found;
}

uint64_t advanced_camera_locate_controller_vtable(const uint8_t *image, uint64_t size) {
    /* The constructor sets the three override slots to 1e7 and then loads its vtable (lea rdx,[rip+X], vptr X + 0x10)
     * 0x60 bytes on; the controller's reset has the same three stores without the load. */
    static const uint8_t sentinels[] = {0xc7, 0x83, 0xec, 0x0a, 0x00, 0x00, 0x80, 0x96, 0x18, 0x4b, 0xc7, 0x83, 0xf0, 0x0a, 0x00,
                                        0x00, 0x80, 0x96, 0x18, 0x4b, 0xc7, 0x83, 0xf4, 0x0a, 0x00, 0x00, 0x80, 0x96, 0x18, 0x4b};
    static const uint8_t zoom_cap_read[] = {0xc5, 0xfa, 0x10, 0x86, 0xc8, 0x00, 0x00, 0x00}; /* vmovss xmm0,[rsi+0xc8] */
    if (!image || size < sizeof(sentinels) + 0x70) return 0;
    uint64_t found = 0;
    unsigned count = 0;
    for (uint64_t at = 0; at + sizeof(sentinels) + 0x70 <= size; ++at) {
        if (image[at] != 0xc7 || memcmp(image + at, sentinels, sizeof(sentinels)) != 0) continue;
        const uint8_t *lea = image + at + 0x60;
        if (lea[0] != 0x48 || lea[1] != 0x8d || lea[2] != 0x15) continue;
        int32_t displacement;
        load(&displacement, lea + 3, sizeof(displacement));
        const int64_t table = (int64_t)(at + 0x67) + displacement;
        if (table < 0 || (uint64_t)table + 0x10 + 0x8c8 > size) continue;
        const uint64_t vtable = (uint64_t)table + 0x10;
        uint64_t gameplay, tick;
        /* Its gameplay state (slot +0x430) caps the desired zoom by the camera's zoom cap; its update (+0x8c0) is code. */
        if (!image_slot(image, size, vtable + 0x430, &gameplay) || !image_slot(image, size, vtable + 0x8c0, &tick)) continue;
        if (occurrences(image, size, gameplay, 0x1900, zoom_cap_read, sizeof(zoom_cap_read)) != 2 || image[tick] != 0x55)
            continue;
        found = vtable;
        ++count;
    }
    return count == 1 ? found : 0;
}

/* ---- the fairy pointer ---- */

/* mov eax,[rbp-0x38]; xor edi,edi */
static const uint8_t kPointerRead[] = {0x8b, 0x45, 0xc8, 0x31, 0xff};

void GUEST_HOOK_ABI advanced_camera_pointer_hook(GuestRegs *regs) {
    const AdvancedCameraAffine affine = advanced_camera_pointer_mapping();
    if (affine.a == 1.0f && affine.b == 0.0f && affine.c == 0.0f && affine.d == 1.0f && affine.e == 0.0f && affine.f == 0.0f)
        return;
    float x, y;
    load(&x, (const void *)(uintptr_t)(regs->rbp - POINTER_X), sizeof(x));
    load(&y, (const void *)(uintptr_t)(regs->rbp - POINTER_Y), sizeof(y));
    if (!isfinite(x) || !isfinite(y)) return;
    const float moved_x = affine.a * x + affine.c * y + affine.e, moved_y = affine.b * x + affine.d * y + affine.f;
    memcpy((void *)(uintptr_t)(regs->rbp - POINTER_X), &moved_x, sizeof(moved_x));
    memcpy((void *)(uintptr_t)(regs->rbp - POINTER_Y), &moved_y, sizeof(moved_y));
}

size_t advanced_camera_pointer_stub_bytes(void) {
    return guest_hook_stub_size();
}

int advanced_camera_pointer_install(uint8_t *image, uint64_t size, uint64_t entry, uint32_t site, uint8_t *stubs,
                                    size_t stubs_size) {
    if (!image || !stubs || !site || stubs_size < advanced_camera_pointer_stub_bytes()) return 0;
    GuestHook hook;
    memset(&hook, 0, sizeof(hook));
    hook.name = "pointer draw";
    hook.offset = site;
    hook.length = sizeof(kPointerRead);
    memcpy(hook.original, kPointerRead, sizeof(kPointerRead));
    hook.handler = advanced_camera_pointer_hook;
    const GuestImageId id = {size, entry};
    size_t bad = 0;
    return guest_hooks_install(image, size, entry, &id, &hook, 1, stubs, stubs_size, &bad) == GUEST_HOOK_OK;
}
