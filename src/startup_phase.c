#include "startup_phase.h"

#include <time.h>

static const char *current_phase = "process start";

void dcp_startup_phase(const char *phase) {
    __atomic_store_n(&current_phase, phase, __ATOMIC_RELEASE);
}

const char *dcp_startup_phase_current(void) {
    return __atomic_load_n(&current_phase, __ATOMIC_ACQUIRE);
}

static long long milestone_clock_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static long long first_milestone_at;
static long long milestone_at[DCP_MILESTONE_COUNT];
static void (*title_observer)(void);

void dcp_startup_set_title_observer(void (*observe)(void)) {
    __atomic_store_n(&title_observer, observe, __ATOMIC_RELEASE);
}

void dcp_startup_milestone(DcpStartupMilestone milestone) {
    if ((unsigned)milestone >= DCP_MILESTONE_COUNT || __atomic_load_n(&milestone_at[milestone], __ATOMIC_ACQUIRE)) return;
    const long long now = milestone_clock_ms() + 1; /* 0 means not reached */
    long long expected = 0;
    __atomic_compare_exchange_n(&first_milestone_at, &expected, now, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    expected = 0;
    if (!__atomic_compare_exchange_n(&milestone_at[milestone], &expected, now, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ||
        milestone != DCP_MILESTONE_TITLE)
        return;
    void (*observe)(void) = __atomic_exchange_n(&title_observer, (void (*)(void))0, __ATOMIC_ACQ_REL);
    if (observe) observe();
}

long long dcp_startup_milestone_ms(DcpStartupMilestone milestone) {
    if ((unsigned)milestone >= DCP_MILESTONE_COUNT) return -1;
    const long long at = __atomic_load_n(&milestone_at[milestone], __ATOMIC_ACQUIRE);
    return at ? at - __atomic_load_n(&first_milestone_at, __ATOMIC_ACQUIRE) : -1;
}

const char *dcp_startup_milestone_name(DcpStartupMilestone milestone) {
    static const char *const names[DCP_MILESTONE_COUNT] = {"guest_entry", "system_font", "save_check", "title"};
    return (unsigned)milestone < DCP_MILESTONE_COUNT ? names[milestone] : "unknown";
}

static void (*exit_report)(void);

void dcp_startup_set_exit_report(void (*report)(void)) {
    __atomic_store_n(&exit_report, report, __ATOMIC_RELEASE);
}

void dcp_startup_exit_report(void) {
    void (*report)(void) = __atomic_exchange_n(&exit_report, (void (*)(void))0, __ATOMIC_ACQ_REL);
    if (report) report();
}
