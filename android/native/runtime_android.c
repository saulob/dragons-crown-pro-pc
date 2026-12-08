/* SPDX-License-Identifier: GPL-2.0-or-later
 * Narrow Android bridges for desktop runtime dependencies that are not built on Android yet (GPU video core,
 * online play, desktop log lifecycle). Keeps desktop runtime_*.c shared without faking
 * unsupported subsystems. */
#include "dcpgpu.h"
#include "dcp_android_log.h"
#include "runtime.h"
#include "runtime_log.h"
#include "runtime_online.h"
#include "runtime_videoout.h"

#include <stdio.h>

/* Offline-first on Android bring-up; online play stays disabled without faking network connectivity. */
uintptr_t runtime_online_resolve(const char *name) { (void)name; return 0; }

/* Boss Battle desktop hook is not active on Android bring-up. */
int boss_battle_session_active(void) { return 0; }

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
void dcpgpu_debug_title_tick(int cursor) { (void)cursor; }
int dcpgpu_native_frames_target(void) { return 1; }
int dcpgpu_native_frames_allowed(void) { return 0; }
void dcpgpu_native_frames_activate(int frames_per_tick) { (void)frames_per_tick; }
int dcpgpu_vsync_enabled(void) { return 1; }
void dcpgpu_present_counts(DcpPresentCounts *out) { if (out) *out = (DcpPresentCounts){0}; }
#endif
