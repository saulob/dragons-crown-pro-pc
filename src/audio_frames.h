/* AudioOut sample conversion shared by every audio backend, and the single-producer single-consumer byte ring the
 * Android sink plays from. Header-only so the focused tests exercise the same code. */
#ifndef DCP_AUDIO_FRAMES_H
#define DCP_AUDIO_FRAMES_H

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define AUDIO_VOLUME_0DB 32768

/* Applies per-channel volume and maps PS4 8ch (L R C LFE SL SR BL BR) to the 7.1 order SDL and the stereo fold use
 * (FL FR C LFE BL BR SL SR); std_layout buffers are already in that order. */
static inline void audio_convert_frames(const void *data, unsigned char *out, size_t frames, int channels, int is_float,
                                        int std_layout, const int32_t volume[8]) {
    static const int remap[8] = {0, 1, 2, 3, 6, 7, 4, 5};
    for (size_t f = 0; f < frames; ++f) {
        for (int c = 0; c < channels; ++c) {
            const int target = channels == 8 && !std_layout ? remap[c] : c;
            const size_t from = f * (size_t)channels + (size_t)c, to = f * (size_t)channels + (size_t)target;
            const float gain = (float)volume[c] / AUDIO_VOLUME_0DB;
            if (is_float) {
                float v;
                memcpy(&v, (const unsigned char *)data + from * 4, 4);
                v *= gain;
                memcpy(out + to * 4, &v, 4);
            } else {
                int16_t v;
                memcpy(&v, (const unsigned char *)data + from * 2, 2);
                v = (int16_t)((float)v * gain);
                memcpy(out + to * 2, &v, 2);
            }
        }
    }
}

/* SDL's 7.1-to-stereo matrix keeps only ~0.21 of the front channels (-13.5 dB), so the game was far too quiet on
 * stereo outputs. Folds 7.1-ordered frames to stereo in place: fronts at full level, center and surrounds at -3 dB,
 * LFE dropped, clamped. Returns the stereo byte count. */
static inline size_t audio_downmix_stereo(unsigned char *buf, size_t frames, int is_float) {
    const float k = 0.70710678f;
    for (size_t f = 0; f < frames; ++f) {
        float s[8], lr[2];
        for (int c = 0; c < 8; ++c) {
            if (is_float) {
                memcpy(&s[c], buf + (f * 8 + (size_t)c) * 4, 4);
            } else {
                int16_t v;
                memcpy(&v, buf + (f * 8 + (size_t)c) * 2, 2);
                s[c] = (float)v / 32768.0f;
            }
        }
        lr[0] = s[0] + k * (s[2] + s[4] + s[6]);
        lr[1] = s[1] + k * (s[2] + s[5] + s[7]);
        for (int c = 0; c < 2; ++c) {
            const float v = lr[c] < -1.0f ? -1.0f : lr[c] > 1.0f ? 1.0f : lr[c];
            if (is_float) {
                memcpy(buf + (f * 2 + (size_t)c) * 4, &v, 4);
            } else {
                const int16_t o = (int16_t)(v * 32767.0f);
                memcpy(buf + (f * 2 + (size_t)c) * 2, &o, 2);
            }
        }
    }
    return frames * 2 * (is_float ? 4u : 2u);
}

/* Byte counters only grow; the producer moves `written`, the consumer `consumed`. A clear from the producer is a
 * request (`skip_to`) the consumer honours, so neither side ever writes the other's counter. */
typedef struct {
    unsigned char *data;
    size_t capacity;
    _Atomic uint64_t written, consumed, skip_to;
    _Atomic uint64_t underruns;
} AudioRing;

static inline int audio_ring_init(AudioRing *r, size_t capacity) {
    memset(r, 0, sizeof(*r));
    r->data = (unsigned char *)calloc(1, capacity ? capacity : 1);
    r->capacity = capacity;
    atomic_init(&r->written, 0);
    atomic_init(&r->consumed, 0);
    atomic_init(&r->skip_to, 0);
    atomic_init(&r->underruns, 0);
    return r->data ? 0 : -1;
}
static inline void audio_ring_free(AudioRing *r) {
    free(r->data);
    r->data = NULL;
    r->capacity = 0;
}
static inline size_t audio_ring_queued(const AudioRing *r) {
    const uint64_t written = atomic_load_explicit(&r->written, memory_order_acquire);
    uint64_t from = atomic_load_explicit(&r->consumed, memory_order_acquire);
    const uint64_t skip = atomic_load_explicit(&r->skip_to, memory_order_acquire);
    if (skip > from) from = skip;
    return written > from ? (size_t)(written - from) : 0;
}
/* Producer. Returns the bytes taken: what does not fit is dropped (the newest data), never overwriting unplayed bytes. */
static inline size_t audio_ring_put(AudioRing *r, const void *src, size_t bytes) {
    const size_t room = r->capacity - audio_ring_queued(r);
    if (bytes > room) bytes = room;
    const uint64_t written = atomic_load_explicit(&r->written, memory_order_relaxed);
    const size_t at = (size_t)(written % r->capacity), first = bytes < r->capacity - at ? bytes : r->capacity - at;
    memcpy(r->data + at, src, first);
    memcpy(r->data, (const unsigned char *)src + first, bytes - first);
    atomic_store_explicit(&r->written, written + bytes, memory_order_release);
    return bytes;
}
/* Producer: drops everything queued so far. */
static inline void audio_ring_clear(AudioRing *r) {
    atomic_store_explicit(&r->skip_to, atomic_load_explicit(&r->written, memory_order_relaxed), memory_order_release);
}
/* Consumer. Fills `bytes` of dst: queued data first, silence for the rest (counted as an underrun). */
static inline size_t audio_ring_take(AudioRing *r, void *dst, size_t bytes) {
    uint64_t consumed = atomic_load_explicit(&r->consumed, memory_order_relaxed);
    const uint64_t skip = atomic_load_explicit(&r->skip_to, memory_order_acquire);
    if (skip > consumed) consumed = skip;
    const uint64_t written = atomic_load_explicit(&r->written, memory_order_acquire);
    size_t have = written > consumed ? (size_t)(written - consumed) : 0;
    if (have > bytes) have = bytes;
    const size_t at = (size_t)(consumed % r->capacity), first = have < r->capacity - at ? have : r->capacity - at;
    memcpy(dst, r->data + at, first);
    memcpy((unsigned char *)dst + first, r->data, have - first);
    if (have < bytes) {
        memset((unsigned char *)dst + have, 0, bytes - have);
        atomic_fetch_add_explicit(&r->underruns, 1, memory_order_relaxed);
    }
    atomic_store_explicit(&r->consumed, consumed + have, memory_order_release);
    return have;
}

#endif
