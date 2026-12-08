/* The synthetic guest CPU self-tests on the desktop native backend: the same routines and models the Android
 * package runs through FEXCore. Also the FEX backend's stop classification, which needs no FEXCore. */
#include "guest_cpu.h"
#include "guest_cpu_stop.h"
#include "guest_selftest.h"

#include <stdio.h>

static int g_stop_failures;

static void expect_stop(const char *name, GuestStop stop, uint64_t exit_rip, uint64_t exit_rsp, int want_return,
                        uint32_t want_trap) {
    const int is_return = guest_stop_is_return(&stop, exit_rip, exit_rsp);
    const GuestFault fault = guest_stop_fault(&stop, exit_rip);
    const int ok = is_return == want_return && (want_return || (fault.trap == want_trap && fault.rip == stop.rip));
    printf("%s  stop: %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) {
        printf("      return %d (expected %d), trap %#x (expected %#x)\n", is_return, want_return, fault.trap, want_trap);
        g_stop_failures++;
    }
}

static int stop_classification_tests(void) {
    const uint64_t exit_rip = 0x7297060000ull, exit_rsp = 0x7000100000ull;
    /* The state FEXCore leaves after the exit stub's hlt (first Android device run: all 21 routines reported #GP). */
    const GuestStop exit_hlt = {1, 13, 0, exit_rip, exit_rsp, 0xf4};
    expect_stop("exit stub hlt is a return", exit_hlt, exit_rip, exit_rsp, 1, 0);

    GuestStop s = exit_hlt;
    s.rsp = exit_rsp - 8;
    expect_stop("exit stub with the return address still pushed", s, exit_rip, exit_rsp, 0, GUEST_FAULT_UNBALANCED);
    s = exit_hlt;
    s.rsp = exit_rsp + 8;
    expect_stop("exit stub with an extra pop", s, exit_rip, exit_rsp, 0, GUEST_FAULT_UNBALANCED);
    s = exit_hlt;
    s.rip = exit_rip + 1;
    s.opcode = 0xcc;
    expect_stop("one byte past the exit stub", s, exit_rip, exit_rsp, 0, 13);
    s = exit_hlt;
    s.rip = 0x73f1e27885ull;
    expect_stop("hlt inside guest code", s, exit_rip, exit_rsp, 0, GUEST_FAULT_STOPPED);
    s.opcode = 0xfa;
    expect_stop("privileged instruction (#GP(0))", s, exit_rip, exit_rsp, 0, 13);
    s = exit_hlt;
    s.opcode = 0xfa;
    expect_stop("#GP(0) at the exit address without hlt", s, exit_rip, exit_rsp, 0, 13);
    s = exit_hlt;
    s.error = (0x0d << 3) | 2;
    s.opcode = 0xcd;
    expect_stop("int 0x0d", s, exit_rip, exit_rsp, 0, 13);
    s = exit_hlt;
    s.trap = 6;
    s.opcode = 0x0f;
    expect_stop("invalid opcode", s, exit_rip, exit_rsp, 0, 6);
    s = exit_hlt;
    s.trap = 14;
    s.error = 4;
    expect_stop("page fault at the exit address", s, exit_rip, exit_rsp, 0, 14);
    s = exit_hlt;
    s.exception = 0;
    s.opcode = -1;
    expect_stop("left the translator without an exception", s, exit_rip, exit_rsp, 0, GUEST_FAULT_STOPPED);
    return g_stop_failures;
}

int main(void) {
    static char report[8192];
    GuestSelfTestSummary summary;
    const int stop_failures = stop_classification_tests();
    const int failed = guest_selftest_run(report, sizeof(report), &summary);
    fputs(report, stdout);
    if (failed < 0) return 1;
    if (guest_cpu_backend() != GUEST_CPU_NATIVE) {
        printf("FAIL  unexpected backend %s on a desktop build\n", guest_cpu_backend_name());
        return 1;
    }
    if (summary.passed == 0) {
        printf("FAIL  no routine ran\n");
        return 1;
    }
    return failed || stop_failures ? 1 : 0;
}
