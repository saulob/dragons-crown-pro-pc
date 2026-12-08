/* SPDX-License-Identifier: GPL-2.0-or-later
 * Synthetic x86-64 routines (no game code) run through guest_cpu.h and checked against C models. */
#ifndef DCP_GUEST_SELFTEST_H
#define DCP_GUEST_SELFTEST_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned passed;
    unsigned failed;
    unsigned skipped;
} GuestSelfTestSummary;

/* Initializes the guest CPU backend and runs every routine on the calling thread. Writes one line per routine
 * (PASS / FAIL / SKIP with the reason) to `report`. Returns the number of failures, or -1 when the backend could
 * not start (the reason is in `report`). */
int guest_selftest_run(char *report, size_t report_size, GuestSelfTestSummary *summary);

#ifdef __cplusplus
}
#endif
#endif
