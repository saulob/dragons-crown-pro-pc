#pragma once

#include <atomic>

extern std::atomic<int> g_assert_failures;

#define ASSERT_MSG(condition, ...)  \
    do {                            \
        if (!(condition)) {         \
            ++g_assert_failures;    \
        }                           \
    } while (false)
