/* AudioOut conversion (volume, PS4 8ch to 7.1 order, stereo fold) and the ring the Android sink plays from.
 * Headless: no audio device is opened. */
#include "audio_frames.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>

static int checks, failures;
#define CHECK(condition) do { ++checks; if (!(condition)) { ++failures; printf("FAIL line %d: %s\n", __LINE__, #condition); } } while (0)

static int close_to(float a, float b) { return fabsf(a - b) < 1e-5f; }
static float float_at(const unsigned char *buffer, size_t index) {
    float v;
    memcpy(&v, buffer + index * 4, 4);
    return v;
}
static int16_t s16_at(const unsigned char *buffer, size_t index) {
    int16_t v;
    memcpy(&v, buffer + index * 2, 2);
    return v;
}

/* PS4 L R C LFE SL SR BL BR becomes FL FR C LFE BL BR SL SR; per-channel volume applies to the source channel. */
static void test_eight_channel_float_mapping_and_volume(void) {
    const float in[16] = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, -0.1f, -0.2f, -0.3f, -0.4f, -0.5f, -0.6f, -0.7f, -0.8f};
    int32_t volume[8];
    for (int c = 0; c < 8; ++c) volume[c] = AUDIO_VOLUME_0DB;
    volume[4] = AUDIO_VOLUME_0DB / 2;
    unsigned char out[16 * 4];
    audio_convert_frames(in, out, 2, 8, 1, 0, volume);
    const float expected[8] = {0.1f, 0.2f, 0.3f, 0.4f, 0.7f, 0.8f, 0.25f, 0.6f};
    for (int c = 0; c < 8; ++c) CHECK(close_to(float_at(out, (size_t)c), expected[c]));
    CHECK(close_to(float_at(out, 8 + 4), -0.7f) && close_to(float_at(out, 8 + 6), -0.25f));

    audio_convert_frames(in, out, 2, 8, 1, 1, volume);
    for (int c = 0; c < 8; ++c) CHECK(close_to(float_at(out, (size_t)c), c == 4 ? 0.25f : in[c]));
}

static void test_stereo_and_mono_s16_keep_order(void) {
    const int16_t in[4] = {1000, -2000, 32767, -32768};
    int32_t volume[8];
    for (int c = 0; c < 8; ++c) volume[c] = AUDIO_VOLUME_0DB;
    volume[1] = 0;
    unsigned char out[8];
    audio_convert_frames(in, out, 2, 2, 0, 0, volume);
    CHECK(s16_at(out, 0) == 1000 && s16_at(out, 1) == 0 && s16_at(out, 2) == 32767 && s16_at(out, 3) == 0);
    audio_convert_frames(in, out, 4, 1, 0, 0, volume);
    CHECK(s16_at(out, 0) == 1000 && s16_at(out, 1) == -2000 && s16_at(out, 3) == -32768);
}

/* Fronts at full level, center and surrounds at -3 dB, LFE dropped, clamped to [-1, 1]. */
static void test_stereo_fold(void) {
    const float k = 0.70710678f;
    float frames[16] = {0.2f, 0.1f, 0.4f, 1.0f, 0.2f, 0.0f, 0.1f, 0.3f, 0.9f, -0.9f, 0.9f, 1.0f, 0.9f, -0.9f, 0.9f, -0.9f};
    const size_t bytes = audio_downmix_stereo((unsigned char *)frames, 2, 1);
    CHECK(bytes == 2 * 2 * 4);
    CHECK(close_to(frames[0], 0.2f + k * (0.4f + 0.2f + 0.1f)));
    CHECK(close_to(frames[1], 0.1f + k * (0.4f + 0.0f + 0.3f)));
    CHECK(close_to(frames[2], 1.0f) && close_to(frames[3], -1.0f));

    int16_t s16[8] = {16384, -16384, 0, 32767, 0, 0, 0, 0};
    CHECK(audio_downmix_stereo((unsigned char *)s16, 1, 0) == 4);
    CHECK(abs(s16[0] - 16383) <= 1 && abs(s16[1] + 16383) <= 1);
}

static void test_ring_order_wrap_overflow_and_clear(void) {
    AudioRing ring;
    CHECK(audio_ring_init(&ring, 10) == 0);
    unsigned char out[16];
    CHECK(audio_ring_queued(&ring) == 0);
    CHECK(audio_ring_take(&ring, out, 4) == 0 && out[0] == 0 && atomic_load(&ring.underruns) == 1);
    CHECK(audio_ring_put(&ring, "abcdefgh", 8) == 8 && audio_ring_queued(&ring) == 8);
    CHECK(audio_ring_take(&ring, out, 6) == 6 && !memcmp(out, "abcdef", 6));
    /* Wraps past the end; what does not fit is dropped, never overwriting unplayed bytes. */
    CHECK(audio_ring_put(&ring, "123456789", 9) == 8 && audio_ring_queued(&ring) == 10);
    CHECK(audio_ring_take(&ring, out, 12) == 10 && !memcmp(out, "gh12345678", 10) && out[10] == 0 && out[11] == 0);
    CHECK(atomic_load(&ring.underruns) == 2);
    CHECK(audio_ring_put(&ring, "xyz", 3) == 3);
    audio_ring_clear(&ring);
    CHECK(audio_ring_queued(&ring) == 0);
    CHECK(audio_ring_take(&ring, out, 2) == 0);
    CHECK(audio_ring_put(&ring, "QR", 2) == 2 && audio_ring_take(&ring, out, 2) == 2 && !memcmp(out, "QR", 2));
    audio_ring_free(&ring);
    CHECK(ring.data == NULL);
}

/* One producer, one consumer on their own threads: every byte arrives once and in order. */
#define STREAM_BYTES 200000u
static AudioRing shared;
static void *producer(void *arg) {
    (void)arg;
    unsigned char chunk[97];
    uint32_t next = 0;
    for (unsigned spins = 0; next < STREAM_BYTES && spins < 50000000u; ++spins) {
        size_t n = 0;
        while (n < sizeof(chunk) && next + n < STREAM_BYTES) { chunk[n] = (unsigned char)((next + n) * 7u); ++n; }
        next += (uint32_t)audio_ring_put(&shared, chunk, n);
    }
    return NULL;
}
static void test_ring_threads(void) {
    CHECK(audio_ring_init(&shared, 1024) == 0);
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, producer, NULL) == 0);
    unsigned char block[61];
    uint32_t seen = 0;
    int ordered = 1;
    for (unsigned spins = 0; seen < STREAM_BYTES && spins < 50000000u; ++spins) {
        const size_t want = audio_ring_queued(&shared) < sizeof(block) ? audio_ring_queued(&shared) : sizeof(block);
        const size_t got = audio_ring_take(&shared, block, want);
        for (size_t i = 0; i < got; ++i) ordered &= block[i] == (unsigned char)((seen + i) * 7u);
        seen += (uint32_t)got;
    }
    pthread_join(thread, NULL);
    CHECK(seen == STREAM_BYTES && ordered);
    audio_ring_free(&shared);
}

int main(void) {
    test_eight_channel_float_mapping_and_volume();
    test_stereo_and_mono_s16_keep_order();
    test_stereo_fold();
    test_ring_order_wrap_overflow_and_clear();
    test_ring_threads();
    printf("audio frames tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
