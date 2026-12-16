/* SPDX-License-Identifier: GPL-2.0-or-later
 * Android Performance Hints (ADPF) for the game's tick and frame threads. Every call is safe before configure,
 * after shutdown and on Android versions without the API. */
#ifndef DCP_ADPF_H
#define DCP_ADPF_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { DCP_ADPF_TICK = 0, DCP_ADPF_FRAME = 1 };

/* `requested` is the launcher setting; DCP_ADPF=0/1 in the environment overrides it. Starts a fresh run. */
void dcp_adpf_configure(int requested);
void dcp_adpf_register_current_thread(int group);
void dcp_adpf_unregister_current_thread(void);
/* Guest threads: the render thread and its workers join the frame group; another name leaves the frame group. */
void dcp_adpf_guest_thread_named(const char *name);
void dcp_adpf_on_flip(void);
void dcp_adpf_set_background(int background);
void dcp_adpf_shutdown(void);
/* One line for the session log and bug reports. */
void dcp_adpf_describe(char *out, size_t size);

#ifdef __cplusplus
}
#endif
#endif
