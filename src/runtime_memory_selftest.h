/* SPDX-License-Identifier: GPL-2.0-or-later
 * Checks the guest memory manager (runtime_memory.c) through the exports the game resolves, on this host:
 * the PS4 range reservation, direct and flexible mappings, protections, bounds and cleanup (Linux and Android). */
#ifndef DCP_RUNTIME_MEMORY_SELFTEST_H
#define DCP_RUNTIME_MEMORY_SELFTEST_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned passed;
    unsigned failed;
    unsigned skipped;
} MemorySelfTestSummary;

/* NID#library -> export; NULL uses runtime_memory_resolve. */
typedef uintptr_t (*MemorySelfTestResolve)(const char *name);

/* Receives each step's BEGIN line before the step runs and its result line after it; NULL for none. */
typedef void (*MemorySelfTestProgress)(const char *line);

/* Writes one line per check (PASS / FAIL / SKIP / INFO, with the step's elapsed time) to `report`; returns the
 * number of failures. With `guest_cpu`, guest code also reads and writes the mapped memory through guest_cpu.h.
 * Leaves no guest mapping or direct allocation behind; the range reservation and the memory pool stay, as for the
 * game. */
int runtime_memory_selftest_run(char *report, size_t report_size, MemorySelfTestSummary *summary,
                                MemorySelfTestResolve resolve, MemorySelfTestProgress progress, int guest_cpu);

#ifdef __cplusplus
}
#endif
#endif
