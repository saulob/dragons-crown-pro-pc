// dcp: GPU-side assertion failures stop the port with exit code 23.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include "common/assert.h"
#include "common/logging/log.h"

#ifdef __ANDROID__
#include "dcpgpu.h"
// stderr is a pipe the app drains on a thread: drain it before _Exit, or the reason is lost.
extern "C" void dcp_log_block(const char* text);
extern "C" void dcp_vulkan_driver_fatal_stop(const char* what, unsigned long long frames_shown);
#endif

namespace {
std::atomic<void (*)(const char*, int)> fatal_stop{};
}

// The loader's fatal stop: it marks the crash, writes the crash report and drains the log before the process ends.
extern "C" void dcpgpu_set_fatal_stop(void (*stop)(const char* what, int status)) {
    fatal_stop.store(stop, std::memory_order_release);
}

void assert_fail_impl() {
    std::fflush(stdout);
    std::fputs("STOP: GPU library assertion failed (see GPU log above)\n", stderr);
    if (auto* stop = fatal_stop.load(std::memory_order_acquire)) {
        stop("GPU library assertion failed", 23);
    }
#ifdef __ANDROID__
    DcpPresentCounts counts{};
    dcpgpu_present_counts(&counts);
    dcp_vulkan_driver_fatal_stop("GPU library assertion failed", counts.shown);
    dcp_log_block("");
#endif
    std::_Exit(23);
}

[[noreturn]] void unreachable_impl() {
    assert_fail_impl();
    throw std::runtime_error("Unreachable code");
}

void assert_fail_debug_msg(const char* msg) {
    LOG_CRITICAL(Debug, "Assertion Failed!\n{}", msg);
    assert_fail_impl();
}
