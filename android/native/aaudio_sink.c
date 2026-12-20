/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "aaudio_sink.h"

#include "audio_frames.h"
#include "dcp_android_log.h"

#include <aaudio/AAudio.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define SINKS 32
#define SAMPLE_RATE 48000
/* Far above the two-buffer level runtime_audio steers to: the ring only has to absorb device bursts. */
#define RING_MS 500

struct DcpAudioSink {
    pthread_mutex_t lock;
    int lock_ready, used, channels, is_float, frame_bytes;
    AAudioStream *stream;
    AudioRing ring;
    atomic_int playing, reopening;
    _Atomic(AAudioStream *) failed;
};

static DcpAudioSink g_sinks[SINKS];
static pthread_mutex_t g_table = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_foreground = 1, g_focus = 1;

static aaudio_data_callback_result_t on_data(AAudioStream *stream, void *user, void *audio, int32_t frames) {
    (void)stream;
    DcpAudioSink *s = (DcpAudioSink *)user;
    const size_t bytes = (size_t)frames * (size_t)s->frame_bytes;
    audio_ring_take(&s->ring, audio, bytes);
    if (!atomic_load_explicit(&g_focus, memory_order_relaxed)) memset(audio, 0, bytes);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void on_error(AAudioStream *stream, void *user, aaudio_result_t error);

/* Called with s->lock held. Starts the stream when the game screen is in the foreground. */
static aaudio_result_t open_stream(DcpAudioSink *s, char *error, size_t error_size) {
    AAudioStreamBuilder *builder = NULL;
    aaudio_result_t r = AAudio_createStreamBuilder(&builder);
    if (r != AAUDIO_OK) {
        snprintf(error, error_size, "AAudio_createStreamBuilder: %s", AAudio_convertResultToText(r));
        return r;
    }
    const aaudio_format_t format = s->is_float ? AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_PCM_I16;
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSampleRate(builder, SAMPLE_RATE);
    AAudioStreamBuilder_setChannelCount(builder, s->channels);
    AAudioStreamBuilder_setFormat(builder, format);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MUSIC);
    AAudioStreamBuilder_setDataCallback(builder, on_data, s);
    AAudioStreamBuilder_setErrorCallback(builder, on_error, s);
    AAudioStream *stream = NULL;
    r = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (r != AAUDIO_OK) {
        snprintf(error, error_size, "AAudioStreamBuilder_openStream: %s", AAudio_convertResultToText(r));
        return r;
    }
    const int32_t rate = AAudioStream_getSampleRate(stream), channels = AAudioStream_getChannelCount(stream);
    if (rate != SAMPLE_RATE || channels != s->channels || AAudioStream_getFormat(stream) != format) {
        snprintf(error, error_size, "AAudio opened %d Hz, %d ch, format %d instead of %d Hz, %d ch, format %d", rate,
                 channels, (int)AAudioStream_getFormat(stream), SAMPLE_RATE, s->channels, (int)format);
        AAudioStream_close(stream);
        return AAUDIO_ERROR_INVALID_FORMAT;
    }
    s->stream = stream;
    atomic_store(&s->playing, 0);
    if (atomic_load(&g_foreground)) {
        r = AAudioStream_requestStart(stream);
        if (r != AAUDIO_OK) {
            snprintf(error, error_size, "AAudioStream_requestStart: %s", AAudio_convertResultToText(r));
            AAudioStream_close(stream);
            s->stream = NULL;
            return r;
        }
        atomic_store(&s->playing, 1);
    }
    dcp_log("audio: AAudio stream %d ch %s %d Hz, burst %d frames, buffer %d of %d frames, %s, %s", s->channels,
            s->is_float ? "float" : "s16", rate, AAudioStream_getFramesPerBurst(stream),
            AAudioStream_getBufferSizeInFrames(stream), AAudioStream_getBufferCapacityInFrames(stream),
            AAudioStream_getPerformanceMode(stream) == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY ? "low latency" : "normal",
            atomic_load(&s->playing) ? "playing" : "paused (background)");
    return AAUDIO_OK;
}

static void close_stream(DcpAudioSink *s) {
    if (!s->stream) return;
    atomic_store(&s->playing, 0);
    AAudioStream_requestStop(s->stream);
    AAudioStream_close(s->stream);
    s->stream = NULL;
}

/* A stream may not be closed from its own callbacks: the replacement is opened here, on a thread of its own. */
static void *reopen_main(void *arg) {
    DcpAudioSink *s = (DcpAudioSink *)arg;
    pthread_mutex_lock(&s->lock);
    if (s->used && s->stream && s->stream == atomic_load(&s->failed)) {
        close_stream(s);
        audio_ring_clear(&s->ring);
        char error[192] = "";
        const aaudio_result_t r = open_stream(s, error, sizeof(error));
        if (r == AAUDIO_OK) dcp_log("audio: AAudio stream reopened on the current output device");
        else dcp_log("audio: AAudio stream could not be reopened (%s); this port is silent", error);
    }
    atomic_store(&s->failed, NULL);
    atomic_store(&s->reopening, 0);
    pthread_mutex_unlock(&s->lock);
    return NULL;
}

static void on_error(AAudioStream *stream, void *user, aaudio_result_t error) {
    DcpAudioSink *s = (DcpAudioSink *)user;
    atomic_store(&s->playing, 0);
    dcp_log("audio: AAudio stream error: %s", AAudio_convertResultToText(error));
    if (atomic_exchange(&s->reopening, 1)) return;
    atomic_store(&s->failed, stream);
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&thread, &attr, reopen_main, s)) {
        atomic_store(&s->reopening, 0);
        dcp_log("audio: no thread to reopen the AAudio stream; this port is silent");
    }
    pthread_attr_destroy(&attr);
}

DcpAudioSink *dcp_aaudio_open(int channels, int is_float, char *error, size_t error_size) {
    return dcp_aaudio_open_buffered(channels, is_float, RING_MS, error, error_size);
}

DcpAudioSink *dcp_aaudio_open_buffered(int channels, int is_float, int ring_ms, char *error, size_t error_size) {
    if (channels < 1 || channels > 2) {
        snprintf(error, error_size, "%d channels (the AAudio sink takes mono or stereo)", channels);
        return NULL;
    }
    pthread_mutex_lock(&g_table);
    DcpAudioSink *s = NULL;
    for (int i = 0; i < SINKS && !s; ++i) {
        if (!g_sinks[i].lock_ready) {
            pthread_mutex_init(&g_sinks[i].lock, NULL);
            g_sinks[i].lock_ready = 1;
        }
        if (!g_sinks[i].used) s = &g_sinks[i];
    }
    if (!s) {
        pthread_mutex_unlock(&g_table);
        snprintf(error, error_size, "every AAudio sink is in use");
        return NULL;
    }
    pthread_mutex_lock(&s->lock);
    s->used = 1;
    pthread_mutex_unlock(&g_table);
    s->channels = channels;
    s->is_float = is_float;
    s->frame_bytes = channels * (is_float ? 4 : 2);
    aaudio_result_t r = AAUDIO_ERROR_NO_MEMORY;
    if (audio_ring_init(&s->ring, (size_t)SAMPLE_RATE * (size_t)ring_ms / 1000 * (size_t)s->frame_bytes)) {
        snprintf(error, error_size, "no memory for the audio ring");
    } else {
        r = open_stream(s, error, error_size);
        if (r != AAUDIO_OK) audio_ring_free(&s->ring);
    }
    if (r != AAUDIO_OK) s->used = 0;
    pthread_mutex_unlock(&s->lock);
    return r == AAUDIO_OK ? s : NULL;
}

void dcp_aaudio_close(DcpAudioSink *s) {
    if (!s) return;
    pthread_mutex_lock(&s->lock);
    close_stream(s);
    audio_ring_free(&s->ring);
    s->used = 0;
    pthread_mutex_unlock(&s->lock);
}

size_t dcp_aaudio_queued(DcpAudioSink *s) { return s ? audio_ring_queued(&s->ring) : 0; }

void dcp_aaudio_put(DcpAudioSink *s, const void *data, size_t bytes) {
    if (!s || !atomic_load(&s->playing)) return;
    audio_ring_put(&s->ring, data, bytes);
}

void dcp_aaudio_flush(DcpAudioSink *s) {
    if (s) audio_ring_clear(&s->ring);
}

int dcp_aaudio_playing(DcpAudioSink *s) { return s && atomic_load(&s->playing); }

void dcp_aaudio_set_foreground(int foreground) {
    if (atomic_exchange(&g_foreground, foreground ? 1 : 0) == (foreground ? 1 : 0)) return;
    dcp_log("audio: %s", foreground ? "foreground, streams resume" : "background, streams pause");
    for (int i = 0; i < SINKS; ++i) {
        DcpAudioSink *s = &g_sinks[i];
        pthread_mutex_lock(&g_table);
        const int ready = s->lock_ready;
        pthread_mutex_unlock(&g_table);
        if (!ready) continue;
        pthread_mutex_lock(&s->lock);
        if (s->used && s->stream) {
            if (foreground) {
                /* What was queued before the pause is stale: the guest refills from now. */
                audio_ring_clear(&s->ring);
                const aaudio_result_t r = AAudioStream_requestStart(s->stream);
                atomic_store(&s->playing, r == AAUDIO_OK);
                if (r != AAUDIO_OK) dcp_log("audio: AAudioStream_requestStart: %s", AAudio_convertResultToText(r));
            } else {
                atomic_store(&s->playing, 0);
                AAudioStream_requestPause(s->stream);
            }
        }
        pthread_mutex_unlock(&s->lock);
    }
}

void dcp_aaudio_set_focus(int focus) {
    if (atomic_exchange(&g_focus, focus ? 1 : 0) != (focus ? 1 : 0))
        dcp_log("audio: %s", focus ? "audio focus regained" : "audio focus lost, output muted");
}
