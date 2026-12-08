// SPDX-License-Identifier: GPL-2.0-or-later
// Boot milestones of the Android package, each printed once and only when it has really been reached.
#pragma once

#ifdef __ANDROID__
#include <atomic>
#include <cstdio>
#ifdef __cplusplus
extern "C" void dcp_record_gpu_milestone(const char* text);
#else
void dcp_record_gpu_milestone(const char* text);
#endif
#define DCP_GPU_MILESTONE(text)                               \
    do {                                                      \
        static std::atomic_flag logged;                       \
        if (!logged.test_and_set()) {                         \
            dcp_record_gpu_milestone(text);                   \
        }                                                     \
    } while (0)
#else
#define DCP_GPU_MILESTONE(text) \
    do {                        \
    } while (0)
#endif
