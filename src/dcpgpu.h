/* Interface between the loader/runtime and the video core (shadPS4-derived, gpu/shim/dcpgpu.cpp). */
#ifndef DCPGPU_H
#define DCPGPU_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *title;          /* window title */
    const char *serial;         /* CUSA id, names the pipeline cache */
    const char *user_dir;       /* user folder: the pipeline cache lives in its cache folder */
    const char *settings_file;  /* dcp.ini */
    uint32_t sdk_version;       /* from the eboot's procparam */
    uint32_t psf_attributes;    /* param.sfo ATTRIBUTE */
    int32_t width, height;      /* initial window size */
    uint32_t features;          /* DCP_GPU_FEATURE_*: what the game build supports (the Options menu shows only those) */
    int32_t headless;           /* 1: no window and the Null renderer (--headless test boots) */
} DcpGpuConfig;
#define DCP_GPU_FEATURE_RENDER_RESOLUTION (1u << 0)
#define DCP_GPU_FEATURE_TRUE_ULTRAWIDE (1u << 1)
#define DCP_GPU_FEATURE_VOICE_LANGUAGE (1u << 2)
#define DCP_GPU_FEATURE_UNLOCK_GALLERY (1u << 3)
#define DCP_GPU_FEATURE_BOSS_BATTLE (1u << 4)
#define DCP_GPU_FEATURE_ADVANCED_CAMERA (1u << 5)
#define DCP_GPU_FEATURE_AI_COMPANION_COOKING (1u << 6)
#define DCP_GPU_FEATURE_STOP_COOKING_TIMER (1u << 7)
/* 1 when a video core is linked in, 0 for the stub. */
int dcpgpu_available(void);
/* Registers kernel event queues (needed with or without graphics). */
void dcpgpu_register_kernel(void);
/* Creates window, renderer and GPU command processor; 0 on success. */
int dcpgpu_init(const DcpGpuConfig *config);
typedef struct {
    uint64_t flips, blank_flips, draws, dispatches;
    uint32_t width, height; /* the display buffer of the last flip */
} DcpHeadlessStats;
/* What the Null renderer of a headless run saw; zeros otherwise. */
void dcpgpu_headless_stats(DcpHeadlessStats *out);
/* Structured failure detail from the last failed dcpgpu_init call, or empty string. */
const char *dcpgpu_last_error(void);
/* Function for an imported NID ("NID#lib"), or 0 when the video core does not provide it. */
uintptr_t dcpgpu_resolve(const char *scoped_nid);
/* Called first by the loader's fault handler: 1 when a GPU page-tracking fault was handled. */
int dcpgpu_handle_fault(void *context, void *address);
void dcpgpu_dump_guest_writes(void *context);
/* How a GPU assertion ends the process (runtime_log_fatal); without it the assertion only logs and exits. */
void dcpgpu_set_fatal_stop(void (*stop)(const char *what, int status));
/* Number of symbols registered by the video core (diagnostics). */
unsigned dcpgpu_symbol_count(void);
/* Queues the shutdown a closed window performs (clean-exit mark, log finalize, process exit). Callable from any thread;
 * 1 for the first request, 0 with no window or once already requested. */
int dcpgpu_request_close(void);
/* Keyboard text entry and list selection drawn by the video core; begin returns 0 without a window.
 * text poll: 0 typing, 1 confirmed, 2 cancelled. choice poll: -1 open, -2 cancelled, else the index. */
int dcpgpu_text_input_begin(const char *initial_utf8, const char *prompt_utf8);
int dcpgpu_text_input_poll(char *out_utf8, uint64_t size);
int dcpgpu_choice_begin(const char *title, const char *const *items, const char *const *images, int count, int focus);
int dcpgpu_choice_poll(void);
/* The choice list reads PS4 pad button bits from this callback every frame while it is open. */
void dcpgpu_choice_set_input(uint32_t (*buttons)(void));
/* Whether the game's vibration reaches the controllers (the Options menu changes it live). */
int dcpgpu_controller_rumble(void);
void dcpgpu_set_controller_rumble(int enabled);
/* Whether Nintendo Controls trades Cross with Circle and Square with Triangle; the Options menu changes it live. */
int dcpgpu_nintendo_controls(void);
void dcpgpu_set_nintendo_controls(int enabled);
/* Marks a DCP_GPU_FEATURE_* the loader learned about after dcpgpu_init (a hook installed or refused). */
void dcpgpu_set_feature(uint32_t feature, int available);
/* Advanced Camera's settings as the Options menu last set them (advanced_camera_settings.h). */
int dcpgpu_camera_mode(void);
int dcpgpu_camera_zoom(void);
/* Whether L1 + R1 + Options held for two seconds closes the game; the pad hides the chord from the game while it is on. */
int dcpgpu_controller_exit_shortcut(void);
/* 1 while the settings menu is open: the game's pad input should be held neutral. */
int dcpgpu_overlay_captures_input(void);
/* Pad button bits for DcpCommsPadIn.pad_buttons and DcpCommsPadOut.hide_pad_buttons (match dcp::comms::kPad*). */
#define DCP_COMMS_PAD_BACK    (1u << 0)
#define DCP_COMMS_PAD_L1      (1u << 1)
#define DCP_COMMS_PAD_R1      (1u << 2)
#define DCP_COMMS_PAD_DPAD_UP (1u << 3)

/* The Comms Wheel's input, stepped by player 1's pad read: what the pad shows in, what to hide from the game out. `send` is a message id to send now (-1 none). */
typedef struct {
    uint8_t pad_buttons; /* DCP_COMMS_PAD_* held on player 1's gamepad */
    int available;      /* comms_session_available() */
    uint8_t right_x, right_y; /* the sampled right stick, 128 at rest */
    int circle;         /* Circle is held, as the game would see it */
    int cross;          /* Cross is held, from the pad or its key */
    int nav;            /* direction keys held: 1 up, 2 down, 4 left, 8 right */
    int open;           /* open it without the shortcut (Android's game menu) */
} DcpCommsPadIn;
typedef struct {
    int hide_dpad_up, hide_cross, hide_circle, neutral_right_stick, neutral_keyboard_axes;
    uint8_t hide_pad_buttons;
    int send;
} DcpCommsPadOut;
void dcpgpu_comms_wheel_step(const DcpCommsPadIn *in, DcpCommsPadOut *out);
/* DCP_INPUT_LATENCY_TRACE=1: 1 when set; the SDL_GetTicksNS time of the newest host button or key press. */
int dcpgpu_latency_trace_enabled(void);
uint64_t dcpgpu_latency_press_ns(void);

/* 1 while the final presenter should black out the ultrawide side extensions for the frame being built: the real
 * loading/saving fade is drawn, or the fixed-screen transition fallback is active. Set once per guest frame. */
void dcpgpu_ultrawide_side_mask(int wanted);
/* The rows of the game's picture to show, as fractions of its height from the top; the rest is black. 0 and 1 show it
 * all. Set once per guest frame on a target taller than 16:9 (True Aspect Ratio). */
void dcpgpu_present_rows(float top, float bottom);
/* One title menu update (the menu cursor, -1 when the scene is not the title's); presenter telemetry. */
void dcpgpu_debug_title_tick(int cursor);

/* Native high refresh rate (src/native_frames.h). The frames per simulation tick the Frame rate setting asks for at
 * start (1: none), and now with the live VSync; the loader activates the native presentation once the hooks are in. */
int dcpgpu_native_frames_target(void);
int dcpgpu_native_frames_allowed(void);
void dcpgpu_native_frames_activate(int frames_per_tick);
/* The live VSync setting; a change resets the native frame budget learned for the other present mode. */
int dcpgpu_vsync_enabled(void);

/* What the host presenter did with the game's flips so far. */
typedef struct {
    uint64_t flips;    /* guest flips taken */
    uint64_t shown;    /* of which presented (30 FPS retires every second one) */
    uint64_t repeats;  /* presentations of the last frame again */
    uint64_t frame_wait_ns; /* time the GPU thread waited for a free presentation frame */
} DcpPresentCounts;
void dcpgpu_present_counts(DcpPresentCounts *out);
/* This run's presented-frame intervals in the buckets of gpu/shim/dcp_frame_histogram.h, while the game screen was
 * shown; returns how many buckets were copied. */
size_t dcpgpu_frame_times(uint64_t *buckets, size_t count);
/* The game image size the presenter last drew (the internal render resolution); 0 x 0 before the first frame. */
void dcpgpu_render_size(int *width, int *height);

typedef struct {
    uint64_t draw_calls;
    uint64_t shaders_translated;
    uint64_t pipelines_created;
    uint64_t texture_uploads;
    uint64_t bc_uploads;
    uint64_t guest_non_black_samples;
    uint64_t final_non_black_samples;
    /* The non-black counters sample only while the opt-in pixel diagnostics run. */
    int pixel_diag_enabled;
} DcpGpuDiagCounters;
void dcpgpu_set_diag_dir(const char *dir, const char *session_log_path);
void dcpgpu_diag_counters(DcpGpuDiagCounters *out);
#ifdef __cplusplus
}
#endif
#endif
