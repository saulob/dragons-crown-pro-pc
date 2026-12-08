// SPDX-License-Identifier: GPL-2.0-or-later
// dcp: the spin hint and tick counter of the host CPU.
#pragma once

#include <cstdint>

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>

inline void DcpCpuPause() {
    __builtin_ia32_pause();
}
inline std::uint64_t DcpCpuTicks() {
    return __rdtsc();
}
inline double DcpCpuTickHz() {
    return 3.0e9; // nominal TSC rate, for diagnostics only
}
#elif defined(__aarch64__)

inline void DcpCpuPause() {
    asm volatile("yield");
}
inline std::uint64_t DcpCpuTicks() {
    std::uint64_t ticks;
    asm volatile("mrs %0, cntvct_el0" : "=r"(ticks));
    return ticks;
}
inline double DcpCpuTickHz() {
    std::uint64_t hz;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    return static_cast<double>(hz);
}
#else
#error "Unsupported host CPU"
#endif
