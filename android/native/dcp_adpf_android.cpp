// SPDX-License-Identifier: GPL-2.0-or-later
#include "dcp_adpf.h"
#include "dcp_adpf_core.h"
#include "dcp_android_log.h"

#include <android/api-level.h>
#include <dlfcn.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <mutex>

namespace {

// minSdk is below API 33, so every APerformanceHint entry point is looked up at run time.
class LibAndroidApi final : public dcp::adpf::Api {
public:
    LibAndroidApi() {
        void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return;
        Resolve(lib, "APerformanceHint_getManager", get_manager_);
        Resolve(lib, "APerformanceHint_createSession", create_);
        Resolve(lib, "APerformanceHint_closeSession", close_);
        Resolve(lib, "APerformanceHint_updateTargetWorkDuration", update_target_);
        Resolve(lib, "APerformanceHint_reportActualWorkDuration", report_);
        Resolve(lib, "APerformanceHint_setThreads", set_threads_);
        if (get_manager_ && create_ && close_ && update_target_ && report_) manager_ = get_manager_();
    }

    bool Available() const override { return manager_ != nullptr; }
    void* Create(const int32_t* tids, size_t count, int64_t target_ns) override {
        return manager_ ? create_(manager_, tids, count, target_ns) : nullptr;
    }
    void Close(void* session) override { close_(session); }
    bool UpdateTarget(void* session, int64_t target_ns) override { return update_target_(session, target_ns) == 0; }
    bool ReportActual(void* session, int64_t actual_ns) override { return report_(session, actual_ns) == 0; }
    bool SetThreads(void* session, const int32_t* tids, size_t count) override {
        return set_threads_ && set_threads_(session, tids, count) == 0;
    }

private:
    template <typename Fn>
    static void Resolve(void* lib, const char* name, Fn& out) {
        out = reinterpret_cast<Fn>(dlsym(lib, name));
    }

    void* (*get_manager_)() = nullptr;
    void* (*create_)(void*, const int32_t*, size_t, int64_t) = nullptr;
    void (*close_)(void*) = nullptr;
    int (*update_target_)(void*, int64_t) = nullptr;
    int (*report_)(void*, int64_t) = nullptr;
    int (*set_threads_)(void*, const int32_t*, size_t) = nullptr;
    void* manager_ = nullptr;
};

class ThreadCpuClock final : public dcp::adpf::Clock {
public:
    int64_t ThreadCpuNs(int32_t tid) override {
        // The kernel's per-thread scheduler clock id (what pthread_getcpuclockid builds), readable for any tid.
        const clockid_t id = static_cast<clockid_t>((~static_cast<unsigned>(tid) << 3) | 6);
        timespec ts{};
        if (clock_gettime(id, &ts) != 0) return -1;
        return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
    }
};

std::mutex g_lock;
dcp::adpf::Controller g_controller;
ThreadCpuClock g_clock;

dcp::adpf::Api* SharedApi() {
    static LibAndroidApi api;
    return &api;
}

void LogLine(const char* line) { dcp_log("%s\n", line); }

int64_t NowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

bool IsFrameThread(const char* name) {
    return std::strcmp(name, "RenderDLThread") == 0 || std::strncmp(name, "RenderDLThreadLocal", 19) == 0;
}

} // namespace

extern "C" void dcp_adpf_configure(int requested) {
    const char* forced = std::getenv("DCP_ADPF");
    const bool overridden = forced && (forced[0] == '0' || forced[0] == '1');
    const bool want = overridden ? forced[0] == '1' : requested != 0;
    const int api_level = android_get_device_api_level();
    std::lock_guard lock(g_lock);
    g_controller.Configure(api_level >= dcp::adpf::kMinApiLevel ? SharedApi() : nullptr, &g_clock, LogLine, want, api_level);
    if (overridden) dcp_log("performance hints: DCP_ADPF=%c overrides the launcher setting (%s)\n", forced[0], requested ? "On" : "Off");
}

extern "C" void dcp_adpf_register_current_thread(int group) {
    std::lock_guard lock(g_lock);
    g_controller.AddThread(group == DCP_ADPF_TICK ? dcp::adpf::Group::Tick : dcp::adpf::Group::Frame, gettid());
}

extern "C" void dcp_adpf_unregister_current_thread(void) {
    std::lock_guard lock(g_lock);
    g_controller.RemoveThread(gettid());
}

extern "C" void dcp_adpf_guest_thread_named(const char* name) {
    if (name && IsFrameThread(name)) {
        dcp_adpf_register_current_thread(DCP_ADPF_FRAME);
        return;
    }
    std::lock_guard lock(g_lock);
    g_controller.RemoveThread(dcp::adpf::Group::Frame, gettid());
}

extern "C" void dcp_adpf_on_flip(void) {
    std::lock_guard lock(g_lock);
    g_controller.OnFlip(NowNs());
}

extern "C" void dcp_adpf_set_background(int background) {
    std::lock_guard lock(g_lock);
    g_controller.SetBackground(background != 0);
}

extern "C" void dcp_adpf_shutdown(void) {
    std::lock_guard lock(g_lock);
    g_controller.Shutdown();
}

extern "C" void dcp_adpf_describe(char* out, size_t size) {
    if (!out || !size) return;
    std::lock_guard lock(g_lock);
    std::snprintf(out, size, "%s", g_controller.Describe().c_str());
}
