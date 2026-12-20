/* SPDX-License-Identifier: GPL-2.0-or-later
 * AudioOut ports on AAudio: each port is a stereo or mono 48 kHz stream that plays from a ring the guest's audio
 * thread fills, so the guest keeps its own clock and never waits on the device. */
#ifndef DCP_AAUDIO_SINK_H
#define DCP_AAUDIO_SINK_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DcpAudioSink DcpAudioSink;

/* NULL with the AAudio error text in `error` when no stream opens. */
DcpAudioSink *dcp_aaudio_open(int channels, int is_float, char *error, size_t error_size);
DcpAudioSink *dcp_aaudio_open_buffered(int channels, int is_float, int ring_ms, char *error, size_t error_size);
/* Drops what has not played yet. Producer thread only. */
void dcp_aaudio_flush(DcpAudioSink *sink);
void dcp_aaudio_close(DcpAudioSink *sink);
size_t dcp_aaudio_queued(DcpAudioSink *sink);
/* Drops what does not fit, and everything while the app is in the background. */
void dcp_aaudio_put(DcpAudioSink *sink, const void *data, size_t bytes);
/* 1 while the stream plays; queue control only makes sense then. */
int dcp_aaudio_playing(DcpAudioSink *sink);
/* From the UI thread: the game or launcher screen is in the foreground, and the app holds audio focus. */
void dcp_aaudio_set_foreground(int foreground);
void dcp_aaudio_set_focus(int focus);

#ifdef __cplusplus
}
#endif

#endif
