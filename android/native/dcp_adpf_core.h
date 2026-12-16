// SPDX-License-Identifier: GPL-2.0-or-later
// Android Dynamic Performance Framework sessions, platform-neutral so the host tests drive them with a mock API.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dcp::adpf {

enum class Group : int { Tick = 0, Frame = 1 };
inline constexpr int kGroups = 2;
inline constexpr int kMinApiLevel = 33;

struct Api {
    virtual ~Api() = default;
    virtual bool Available() const = 0;
    virtual void* Create(const int32_t* tids, size_t count, int64_t target_ns) = 0;
    virtual void Close(void* session) = 0;
    virtual bool UpdateTarget(void* session, int64_t target_ns) = 0;
    virtual bool ReportActual(void* session, int64_t actual_ns) = 0;
    // False when the platform cannot change a session's threads (API 33); the session is recreated instead.
    virtual bool SetThreads(void* session, const int32_t* tids, size_t count) = 0;
};

struct Clock {
    virtual ~Clock() = default;
    // CPU time the thread has run, or -1 once it is gone.
    virtual int64_t ThreadCpuNs(int32_t tid) = 0;
};

using LogFn = void (*)(const char* line);

inline constexpr int64_t kTickNs = 16'683'350;  // the engine ticks at 59.94 Hz
inline constexpr int64_t kMinTargetNs = 4'000'000;
inline constexpr int64_t kMaxTargetNs = 34'000'000;
inline constexpr int64_t kIdleGapNs = 200'000'000;
inline constexpr int64_t kThreadApplyNs = 1'000'000'000;
inline constexpr int64_t kTargetApplyNs = 1'000'000'000;
inline constexpr size_t kMaxThreadsPerGroup = 16;
inline constexpr int kMaxCreateFailures = 3;
inline constexpr int kMaxLoggedEvents = 24;

class Controller {
public:
    // Ends every session and forgets the previous run except whether the app is in the background.
    void Configure(Api* api, Clock* clock, LogFn log, bool requested, int api_level) {
        CloseAll("configure");
        const bool background = background_;
        *this = Controller{};
        background_ = background;
        api_ = api;
        clock_ = clock;
        log_ = log;
        requested_ = requested;
        api_level_ = api_level;
        available_ = api && api_level >= kMinApiLevel && api->Available();
        Log("performance hints: requested=%d available=%d android_api=%d", requested_, available_, api_level_);
        if (requested_ && !available_) Log("performance hints: unavailable, %s", api_level_ < kMinApiLevel ? "needs Android 13 (API 33)" : "libandroid has no APerformanceHint");
    }

    void SetRequested(bool requested) {
        if (requested == requested_) return;
        requested_ = requested;
        Log("performance hints: %s", requested ? "turned on" : "turned off");
        if (!requested) CloseAll("turned off");
        ResetBaselines();
    }

    void AddThread(Group group, int32_t tid) {
        if (tid <= 0) return;
        RemoveThread(tid);
        auto& threads = groups_[Index(group)].threads;
        if (threads.size() >= kMaxThreadsPerGroup) {
            ++dropped_threads_;
            return;
        }
        threads.push_back({tid, -1});
        groups_[Index(group)].dirty = true;
    }

    void RemoveThread(int32_t tid) {
        for (int g = 0; g < kGroups; ++g) RemoveThread(static_cast<Group>(g), tid);
    }

    void RemoveThread(Group which, int32_t tid) {
        auto& group = groups_[Index(which)];
        const auto it = std::find_if(group.threads.begin(), group.threads.end(), [&](const Thread& t) { return t.tid == tid; });
        if (it == group.threads.end()) return;
        group.threads.erase(it);
        group.dirty = true;
    }

    void SetBackground(bool background) {
        if (background == background_) return;
        background_ = background;
        if (background) CloseAll("background");
        ResetBaselines();
    }

    // Once per presented frame: CPU time is read per thread, so waits on VSync, the GPU or I/O never count as work.
    void OnFlip(int64_t now_ns) {
        if (!Active()) return;
        const int64_t interval = last_flip_ns_ ? now_ns - last_flip_ns_ : 0;
        last_flip_ns_ = now_ns;
        if (interval <= 0 || interval > kIdleGapNs) {
            ResetBaselines();
            last_flip_ns_ = now_ns;
            return;
        }
        flip_ema_ns_ = flip_ema_ns_ ? (flip_ema_ns_ * 7 + interval) / 8 : interval;
        for (int g = 0; g < kGroups; ++g) Drive(static_cast<Group>(g), interval, now_ns);
    }

    void Shutdown() { CloseAll("shutdown"); }

    bool Requested() const { return requested_; }
    bool Available() const { return available_; }
    bool Active() const { return requested_ && available_ && !background_; }
    bool HasSession(Group group) const { return groups_[Index(group)].session != nullptr; }
    size_t ThreadCount(Group group) const { return groups_[Index(group)].threads.size(); }
    int64_t Target(Group group) const { return groups_[Index(group)].target_ns; }
    int Reports(Group group) const { return groups_[Index(group)].reports; }
    int SessionsCreated() const { return sessions_created_; }
    int TargetChanges() const { return target_changes_; }
    int Errors() const { return errors_; }

    std::string Describe() const {
        char text[320];
        std::snprintf(text, sizeof(text),
                      "android_performance_hints: requested=%d available=%d active=%d android_api=%d "
                      "threads tick=%zu frame=%zu dropped=%zu target_ms tick=%.2f frame=%.2f sessions=%d target_changes=%d errors=%d",
                      requested_, available_, Active() && (HasSession(Group::Tick) || HasSession(Group::Frame)), api_level_,
                      ThreadCount(Group::Tick), ThreadCount(Group::Frame), dropped_threads_, Target(Group::Tick) / 1e6,
                      Target(Group::Frame) / 1e6, sessions_created_, target_changes_, errors_);
        return text;
    }

private:
    struct Thread {
        int32_t tid;
        int64_t last_cpu_ns;
    };
    struct GroupState {
        std::vector<Thread> threads;
        void* session = nullptr;
        int64_t target_ns = 0;
        int64_t last_target_change_ns = 0;
        int64_t last_thread_apply_ns = 0;
        int create_failures = 0;
        int reports = 0;
        bool dirty = false;
    };

    static int Index(Group group) { return static_cast<int>(group); }

    int64_t WantedTarget(Group group) const {
        if (group == Group::Tick) return kTickNs;
        return std::clamp(flip_ema_ns_, kMinTargetNs, kMaxTargetNs);
    }

    void Drive(Group group, int64_t interval, int64_t now_ns) {
        GroupState& state = groups_[Index(group)];
        // The busiest thread is the critical path; summing would count parallel work twice.
        int64_t busiest = -1;
        bool lost = false;
        for (auto it = state.threads.begin(); it != state.threads.end();) {
            const int64_t cpu = clock_->ThreadCpuNs(it->tid);
            if (cpu < 0) {
                it = state.threads.erase(it);
                lost = true;
                continue;
            }
            if (it->last_cpu_ns >= 0 && cpu >= it->last_cpu_ns) busiest = std::max(busiest, cpu - it->last_cpu_ns);
            it->last_cpu_ns = cpu;
            ++it;
        }
        if (lost) state.dirty = true;
        if (state.threads.empty()) {
            Close(state, group, "no threads");
            return;
        }
        if (!state.session) {
            Open(state, group, now_ns);
            return;
        }
        if (state.dirty && now_ns - state.last_thread_apply_ns >= kThreadApplyNs) ApplyThreads(state, group, now_ns);
        if (!state.session) return;
        const int64_t wanted = WantedTarget(group);
        if (now_ns - state.last_target_change_ns >= kTargetApplyNs && Differs(wanted, state.target_ns)) {
            if (api_->UpdateTarget(state.session, wanted)) {
                ++target_changes_;
                Log("performance hints: %s target %.2f ms", Name(group), wanted / 1e6);
                state.target_ns = wanted;
            } else {
                Error(group, "updateTargetWorkDuration failed");
            }
            state.last_target_change_ns = now_ns;
        }
        if (busiest <= 0) return;
        // A flip may cover part of a tick or several ticks (native high refresh); report work per target period.
        const int64_t actual = group == Group::Tick ? busiest * state.target_ns / interval : busiest;
        if (api_->ReportActual(state.session, std::max<int64_t>(actual, 1))) {
            ++state.reports;
        } else {
            Error(group, "reportActualWorkDuration failed");
        }
    }

    static bool Differs(int64_t a, int64_t b) { return (a > b ? a - b : b - a) * 10 > b; }

    void Open(GroupState& state, Group group, int64_t now_ns) {
        if (state.create_failures >= kMaxCreateFailures) return;
        std::vector<int32_t> tids = Tids(state);
        const int64_t target = WantedTarget(group);
        state.session = api_->Create(tids.data(), tids.size(), target);
        state.last_thread_apply_ns = now_ns;
        state.last_target_change_ns = now_ns;
        state.dirty = false;
        if (!state.session) {
            ++state.create_failures;
            Error(group, state.create_failures >= kMaxCreateFailures ? "createSession failed, giving up for this run" : "createSession failed");
            return;
        }
        state.target_ns = target;
        ++sessions_created_;
        Log("performance hints: %s session opened, %zu thread(s), target %.2f ms", Name(group), tids.size(), target / 1e6);
    }

    void ApplyThreads(GroupState& state, Group group, int64_t now_ns) {
        std::vector<int32_t> tids = Tids(state);
        state.dirty = false;
        state.last_thread_apply_ns = now_ns;
        if (api_->SetThreads(state.session, tids.data(), tids.size())) {
            Log("performance hints: %s session now has %zu thread(s)", Name(group), tids.size());
            return;
        }
        Close(state, group, "thread set changed");
        Open(state, group, now_ns);
    }

    void Close(GroupState& state, Group group, const char* reason) {
        if (!state.session) return;
        api_->Close(state.session);
        state.session = nullptr;
        state.target_ns = 0;
        Log("performance hints: %s session closed (%s)", Name(group), reason);
    }

    void CloseAll(const char* reason) {
        for (int g = 0; g < kGroups; ++g) Close(groups_[g], static_cast<Group>(g), reason);
    }

    void ResetBaselines() {
        last_flip_ns_ = 0;
        for (auto& group : groups_)
            for (auto& thread : group.threads) thread.last_cpu_ns = -1;
    }

    static std::vector<int32_t> Tids(const GroupState& state) {
        std::vector<int32_t> tids;
        tids.reserve(state.threads.size());
        for (const auto& thread : state.threads) tids.push_back(thread.tid);
        return tids;
    }

    static const char* Name(Group group) { return group == Group::Tick ? "tick" : "frame"; }

    void Error(Group group, const char* what) {
        ++errors_;
        Log("performance hints: %s %s", Name(group), what);
    }

    template <typename... Args>
    void Log(const char* format, Args... args) {
        if (!log_ || logged_ >= kMaxLoggedEvents) return;
        char line[192];
        if constexpr (sizeof...(Args) == 0) {
            std::snprintf(line, sizeof(line), "%s", format);
        } else {
            std::snprintf(line, sizeof(line), format, args...);
        }
        log_(line);
        if (++logged_ == kMaxLoggedEvents) log_("performance hints: further events are not logged");
    }

    Api* api_ = nullptr;
    Clock* clock_ = nullptr;
    LogFn log_ = nullptr;
    GroupState groups_[kGroups];
    int64_t last_flip_ns_ = 0;
    int64_t flip_ema_ns_ = 0;
    int api_level_ = 0;
    int sessions_created_ = 0;
    int target_changes_ = 0;
    int errors_ = 0;
    int logged_ = 0;
    size_t dropped_threads_ = 0;
    bool requested_ = false;
    bool available_ = false;
    bool background_ = false;
};

} // namespace dcp::adpf
