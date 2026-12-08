/* SPDX-License-Identifier: GPL-2.0-or-later
 * Logging for the Android package: logcat (tag DCP) plus a persistent file in the app's private storage. */
#ifndef DCP_ANDROID_LOG_H
#define DCP_ANDROID_LOG_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Appends to the session log the launcher created (logs/dcp_android_NNN.log); may be called again to switch files.
 * 0 on success. */
int dcp_log_attach(const char *path);
const char *dcp_log_path(void);
void dcp_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Writes a multi-line text block, one log line per text line. */
void dcp_log_block(const char *text);
/* Redirects stdout and stderr (FEXCore, shared desktop code) into the log. */
void dcp_log_capture_stdio(void);
/* Async-signal-safe: appends a raw message to the open log file. */
void dcp_log_signal_safe(const char *text, size_t length);

#ifdef __cplusplus
}
#endif
#endif
