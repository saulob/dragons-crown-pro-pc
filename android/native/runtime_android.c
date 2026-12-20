/* SPDX-License-Identifier: GPL-2.0-or-later
 * Narrow Android bridges for desktop runtime dependencies that are not built on Android (the desktop log lifecycle,
 * and the video core in a package built without -Gpu). Keeps desktop runtime_*.c shared without faking
 * unsupported subsystems. */
#include "dcpgpu.h"
#include "dcp_android_log.h"
#include "game_settings_android.h"
#include "game_surface.h"
#include "runtime.h"
#include "runtime_log.h"
#include "runtime_videoout.h"

#include <stdio.h>

/* Desktop log hooks forwarded to stdio / Android session log. */
void runtime_log_mark_clean_exit(void) {}
void runtime_log_mark_crash(void) {}
void runtime_log_flush(void) { fflush(NULL); }
void runtime_log_finalize(void) { fflush(NULL); }

/* The build without the video core (no -Gpu): libSceVideoOut port state comes from runtime_videoout.c;
 * libSceGnmDriver and presentation stay unresolved and stop the boot with their names. */
#ifndef DCP_ANDROID_GPU
int dcpgpu_available(void) { return 0; }
void dcpgpu_register_kernel(void) {}
int dcpgpu_init(const DcpGpuConfig *config) { (void)config; return -1; }
const char *dcpgpu_last_error(void) { return "video core not built into this package (-Gpu required)"; }
void dcpgpu_headless_stats(DcpHeadlessStats *out) { if (out) *out = (DcpHeadlessStats){0}; }
uintptr_t dcpgpu_resolve(const char *scoped_nid) { return runtime_videoout_resolve(scoped_nid); }
int dcpgpu_handle_fault(void *context, void *address) { (void)context; (void)address; return 0; }
void dcpgpu_dump_guest_writes(void *context) { (void)context; }
unsigned dcpgpu_symbol_count(void) { return 0; }
int dcpgpu_request_close(void) { return 0; }
int dcpgpu_text_input_begin(const char *initial_utf8, const char *prompt_utf8) { (void)initial_utf8; (void)prompt_utf8; return 0; }
int dcpgpu_text_input_poll(char *out_utf8, uint64_t size) { (void)out_utf8; (void)size; return 2; }
int dcpgpu_choice_begin(const char *title, const char *const *items, const char *const *images, int count, int focus) {
    (void)title; (void)items; (void)images; (void)count; (void)focus; return 0;
}
int dcpgpu_choice_poll(void) { return -2; }
void dcpgpu_choice_set_input(uint32_t (*buttons)(void)) { (void)buttons; }
int dcpgpu_controller_rumble(void) { return 0; }
void dcpgpu_set_controller_rumble(int enabled) { (void)enabled; }
int dcpgpu_nintendo_controls(void) { return 0; }
void dcpgpu_set_nintendo_controls(int enabled) { (void)enabled; }
void dcpgpu_set_feature(uint32_t feature, int available) { (void)feature; (void)available; }
int dcpgpu_camera_mode(void) { return 0; }
int dcpgpu_camera_zoom(void) { return 0; }
int dcpgpu_controller_exit_shortcut(void) { return 0; }
int dcpgpu_overlay_captures_input(void) { return 0; }
void dcpgpu_comms_wheel_step(const DcpCommsPadIn *in, DcpCommsPadOut *out) {
    (void)in;
    if (out) { *out = (DcpCommsPadOut){.send = -1}; }
}
int dcpgpu_latency_trace_enabled(void) { return 0; }
uint64_t dcpgpu_latency_press_ns(void) { return 0; }
void dcpgpu_ultrawide_side_mask(int wanted) { (void)wanted; }
void dcpgpu_present_rows(float top, float bottom) { (void)top; (void)bottom; }
void dcpgpu_debug_title_tick(int cursor) { (void)cursor; }
int dcpgpu_native_frames_target(void) { return 1; }
int dcpgpu_native_frames_allowed(void) { return 0; }
void dcpgpu_native_frames_activate(int frames_per_tick) { (void)frames_per_tick; }
int dcpgpu_vsync_enabled(void) { return 1; }
void dcpgpu_present_counts(DcpPresentCounts *out) { if (out) *out = (DcpPresentCounts){0}; }

void dcp_game_ui_finger(int action, int64_t finger, float x, float y) { (void)action; (void)finger; (void)x; (void)y; }
void dcp_game_ui_key(int key) { (void)key; }
int dcp_game_text_request(char *prompt, size_t prompt_size, char *initial, size_t initial_size) {
    (void)prompt; (void)prompt_size; (void)initial; (void)initial_size; return 0;
}
void dcp_game_text_finish(const char *text, int accepted) { (void)text; (void)accepted; }

/* The dcp.ini reader is the video core's; without it a boot keeps every desktop default. */
void dcp_android_game_settings_read(const char *settings_file, DcpAndroidGameSettings *out) {
    (void)settings_file;
    if (!out) return;
    *out = (DcpAndroidGameSettings){.experience_multiplier = 1, .movement_speed = 1, .damage_taken = 100,
                                    .damage_multiplier = 1};
}
#endif
