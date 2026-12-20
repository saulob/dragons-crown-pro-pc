/* Advanced Camera: a presentation camera drawn from the game's own camera. The game's camera task, its controller and
 * the game's pass bank stay untouched, because gameplay (map queries, visibility tests, the shared-camera clamp) and the
 * host-replicated camera target read them. Only the frame commit's copy of each world pass, the copy the executor draws,
 * is moved and scaled. Everything here runs on the game's task thread except the settings readers. */
#ifndef DCP_ADVANCED_CAMERA_H
#define DCP_ADVANCED_CAMERA_H

#include <stddef.h>
#include <stdint.h>

#include "advanced_camera_settings.h"
#include "feature_sites.h"
#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ADVANCED_CAMERA_PASSES 0x2b

typedef struct {
    float x, y;
} AdvancedCameraPoint;

/* The game's camera of the main view as its task left it before the view build. */
typedef struct {
    AdvancedCameraPoint centre;                              /* +0x70 */
    float left, top, right, bottom;                          /* +0x9c..+0xa8 */
    float bound_left, bound_top, bound_right, bound_bottom;  /* +0x88..+0x94: the region the view is fitted to */
    int32_t limit_left, limit_right;                         /* +0xe4/+0xe8: the current region's; +-1e7 when none */
    int32_t stage_left, stage_right;                         /* +0xec/+0xf0: the whole stage's; +-1e7 when none */
    float zoom, zoom_cap;                                    /* +0xc4, +0xc8 */
} AdvancedCameraView;

int advanced_camera_read_view(const uint8_t *camera, AdvancedCameraView *view);

/* A presented camera: its centre and the height of its view, in world units. */
typedef struct {
    float x, y, height;
} AdvancedCameraShot;

/* The view height the game frames a lone player with in this area: 456 over the area's zoom cap; 0 when unknown. */
float advanced_camera_reference_height(const AdvancedCameraView *view);

/* `wanted` kept to what the game itself may show: never wider than the stage allows nor past its ends (the whole stage,
 * so a combat lock does not hold it), and fitted vertically to the region bounds the way the game fits its own view
 * (centred when taller, kept inside otherwise). */
AdvancedCameraShot advanced_camera_fit(const AdvancedCameraView *view, AdvancedCameraShot wanted);

/* A view `growth` times taller than `shot`, whose own rows always stay inside it: `rise` is how far its centre moves
 * from the shot's towards the middle of the region, or only as far as the region's floor or ceiling needs, and
 * [top, bottom] the world rows with art, the shot's and the region's. World units. */
typedef struct {
    float rise, top, bottom;
} AdvancedCameraRows;

AdvancedCameraRows advanced_camera_grow(const AdvancedCameraView *view, AdvancedCameraShot shot, float growth);

/* 1 for a stage no wider than one view (town facility screens, illustrated scenes). */
int advanced_camera_fixed_screen(const AdvancedCameraView *view);

/* Moves `current` towards `target` for one simulation tick: a soft dead zone, an easing rate and a bounded lag on each
 * axis, and in log space for the height. */
AdvancedCameraShot advanced_camera_ease(AdvancedCameraShot current, AdvancedCameraShot target, float width_per_height);

/* Row-vector 4x4 matrices. */
void advanced_camera_pre_translate(float m[16], float tx, float ty);
void advanced_camera_post_scale(float m[16], float scale, float cx, float cy);
void advanced_camera_pre_scale(float m[16], float scale, float cx, float cy);
void advanced_camera_post_translate(float m[16], float tx, float ty);

/* What the commit applies to a world pass: the presented centre's offset from the game's, and the scale of the
 * presented view over the game's (above 1 is closer). */
typedef struct {
    AdvancedCameraPoint offset;
    float scale;
} AdvancedCameraTransform;

int advanced_camera_transform_identity(const AdvancedCameraTransform *transform);

/* Moves a committed set (the bytes of a pass the frame commit copies) for a layer of that parallax: view,
 * view-projection, world-to-window and window-to-world. Projection and viewport stay. */
void advanced_camera_apply_set(uint8_t *set, const AdvancedCameraTransform *transform, float parallax_x, float parallax_y);
/* The same on a single view-projection, for True Ultrawide's playfield window. */
void advanced_camera_apply_view_projection(float m[16], const AdvancedCameraTransform *transform, float parallax_x,
                                           float parallax_y);

/* The 2D affine (x' = a*x + c*y + e, y' = b*x + d*y + f) that moves a point of the fairy pointer's screen pass where the
 * presented playfield draws the world point the game's playfield draws there. */
typedef struct {
    float a, b, c, d, e, f;
} AdvancedCameraAffine;

AdvancedCameraAffine advanced_camera_pointer_affine(const AdvancedCameraTransform *transform, float parallax_x,
                                                    float parallax_y, const float field_forward[16],
                                                    const float field_viewport[16], const float screen_forward[16],
                                                    const float screen_inverse[16]);

/* Why the presented camera is the game's own this tick. */
typedef enum {
    ADVANCED_CAMERA_ACTIVE = 0,
    ADVANCED_CAMERA_DEFAULTS,      /* Original + Dynamic */
    ADVANCED_CAMERA_NO_VIEW,       /* no gameplay view: title, menus, loading */
    ADVANCED_CAMERA_FIXED_SCREEN,  /* a one-screen stage */
    ADVANCED_CAMERA_SCRIPTED,      /* a script or boss owns the camera's target and zoom */
    ADVANCED_CAMERA_REASON_COUNT
} AdvancedCameraReason;

const char *advanced_camera_reason_name(AdvancedCameraReason reason);

/* ---- the per-tick state ---- */

void advanced_camera_reset(void);
/* The settings readers (any thread); NULL reads Original and Dynamic. */
void advanced_camera_set_settings_source(int (*mode)(void), int (*zoom)(void));
/* At the camera task's view build (rdi = the camera); only the main view counts. */
void advanced_camera_observe_camera(const uint8_t *camera);
/* A player unit's tick: its party slot and who controls its seat (Character Highlight: 1 here, 2 another machine). */
void advanced_camera_observe_unit(uint64_t unit, int slot, int kind);
/* True Aspect Ratio, before the settle: the target is `growth` times taller than 16:9 (1 or less: off), the playfield
 * layer drew this frame, and a map screen did. */
void advanced_camera_shape(float growth, int playfield, int map);
/* After the settle: the rows of the target the world fills, as fractions of its height. 0 while only the centred 16:9
 * may show: no gameplay view, a map or an illustration. */
int advanced_camera_rows(float *top, float *bottom);
/* The first pass of a frame commit: decides this tick's transform from what the walk saw. */
void advanced_camera_settle(void);
/* After pass `id` of the main view was copied into `set`; 1 when it was moved. */
int advanced_camera_commit(uint8_t *set, uint32_t id);
/* The bank of the main view's passes, after the settle: the pointer's affine. */
void advanced_camera_observe_bank(const uint8_t *passes);
const AdvancedCameraTransform *advanced_camera_transform(void);
int advanced_camera_pass_parallax(uint32_t id, float *parallax_x, float *parallax_y);
/* The presented camera's centre x and 16:9 view width this tick; 0 while the game's own camera is shown. */
int advanced_camera_presented(float *centre_x, float *width);
/* Moves a view-projection of pass `id` as the commit moves that pass's set; 0 when it does not. */
int advanced_camera_present_view_projection(uint32_t id, float matrix[16]);
AdvancedCameraReason advanced_camera_reason(void);

/* The camera controller behind an actor; its vtable comes from advanced_camera_locate_controller_vtable. */
uint64_t advanced_camera_locate_controller_vtable(const uint8_t *image, uint64_t size);
void advanced_camera_set_controller_vtable(uint64_t vtable);

/* ---- the fairy pointer's draw ---- */

size_t advanced_camera_pointer_stub_bytes(void);
/* Installs the hook at the pointer's draw site; 1 when it is in. */
int advanced_camera_pointer_install(uint8_t *image, uint64_t size, uint64_t entry, uint32_t site, uint8_t *stubs,
                                    size_t stubs_size);
void GUEST_HOOK_ABI advanced_camera_pointer_hook(GuestRegs *regs);
AdvancedCameraAffine advanced_camera_pointer_mapping(void);

#ifdef __cplusplus
}
#endif

#endif
