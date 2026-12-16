/* SPDX-License-Identifier: GPL-2.0-or-later
 * The boundary between guest (PS4 x86-64) code and the host runtime.
 * Adapted from uncharted-android's src/guest_cpu.h (GPL-2.0-or-later), whose FEX design is modeled on
 * Bachata S4's FEX guest engine (MIT, github.com/zenithblue-oss/shadps4-arm64).
 * x86-64 hosts run guest code natively (guest_cpu_native.c); ARM64 hosts run it on FEXCore
 * (guest_cpu_fex.cpp) or report that no backend is available (guest_cpu_none.c).
 * Guest addresses are host addresses on every backend. */
#ifndef DCP_GUEST_CPU_H
#define DCP_GUEST_CPU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Host functions the guest calls take SysV x86-64 arguments on x86-64 hosts; the FEX backend converts them to
 * AAPCS64, so on ARM64 they are ordinary functions. */
#if defined(__x86_64__) || defined(_M_X64)
#define GUEST_HOST_ABI __attribute__((sysv_abi))
#else
#define GUEST_HOST_ABI
#endif

typedef enum { GUEST_CPU_NATIVE, GUEST_CPU_FEX, GUEST_CPU_UNAVAILABLE } GuestCpuBackend;

typedef enum {
    GUEST_FEATURE_AVX,
    GUEST_FEATURE_BMI1,
    GUEST_FEATURE_LZCNT,
    GUEST_FEATURE_MOVBE,
    GUEST_FEATURE_SSE41,
    /* The backend survives a guest trap (hlt, int n) and reports it through guest_cpu_take_fault. */
    GUEST_FEATURE_CONTAINED_FAULTS,
} GuestFeature;

GuestCpuBackend guest_cpu_backend(void);
const char *guest_cpu_backend_name(void);

/* Before any other call. 0 on success; otherwise `error` says why guest code cannot run on this host. */
int guest_cpu_init(char *error, size_t error_size);
int guest_cpu_feature(GuestFeature feature);

/* Guest-callable address of a host function (the function itself on x86-64, an x86 veneer on FEX). */
uintptr_t guest_host_function(const void *fn, const char *name);

#define GUEST_CALL_MAX_ARGS 16
#define GUEST_CALL_MAX_XMM 8
/* Calls guest code `entry` with up to GUEST_CALL_MAX_ARGS integer arguments (SysV: six in registers, the rest on the
 * stack) on the current thread and returns RAX. May be nested inside a host function the guest called. */
uint64_t guest_call(uintptr_t entry, const uint64_t *args, unsigned count);
/* The same with `xmm_count` float or double arguments in xmm0.. as bit patterns (a float in the low 32 bits). */
uint64_t guest_call_xmm(uintptr_t entry, const uint64_t *args, unsigned count, const uint64_t *xmm, unsigned xmm_count);
/* Calls guest code on the guest stack ending at `stack_top` (a guest thread's first call). */
uint64_t guest_call_on_stack(uintptr_t entry, const uint64_t *args, unsigned count, void *stack_top);

/* The current thread's guest TCB (gs base) and guest stack for guest_call. */
void guest_set_gs_base(uint64_t base);
void guest_set_stack(void *stack_top);
/* Releases the current thread's guest state; the next guest_call creates a new one. */
void guest_cpu_thread_exit(void);

/* Process totals of the translating backend (all zero on native execution). An unbalanced entry left the call-return
 * prediction stack elsewhere than it started; a re-centring is a guard-page fault of that stack. */
typedef struct {
    uint64_t contexts_created;
    uint64_t contexts_destroyed;
    uint64_t callret_unbalanced;
    uint64_t callret_recentred;
} GuestCpuStats;
void guest_cpu_stats(GuestCpuStats *out);

/* What the next outermost guest_call on this thread uses: its guest stack [low, high), both 0 until that call
 * creates it, and the return address it pushes (0 when guest code returns natively). */
void guest_cpu_call_info(uint64_t *stack_low, uint64_t *stack_high, uint64_t *return_address);

/* Guest code in [address, address + size) changed or is about to be freed: drop its translations. */
void guest_cpu_invalidate_code(uint64_t address, uint64_t size);

/* First look at a fault signal (siginfo_t *, ucontext_t *): 1 when the backend handled it. */
int guest_cpu_signal(int sig, void *info, void *context);

enum { GUEST_RAX, GUEST_RCX, GUEST_RDX, GUEST_RBX, GUEST_RSP, GUEST_RBP, GUEST_RSI, GUEST_RDI,
       GUEST_R8, GUEST_R9, GUEST_R10, GUEST_R11, GUEST_R12, GUEST_R13, GUEST_R14, GUEST_R15 };
typedef struct {
    uint64_t gpr[16];
    uint64_t rip;
    uint32_t mxcsr;
    uint16_t fcw;
} GuestContext;
/* Inside a host function the guest called (emulating backends only): the caller's state as it resumes, and
 * its replacement. Both return 0 when there is no such call (always on x86-64 hosts). */
int guest_context_get(GuestContext *out);
int guest_context_set(const GuestContext *in);
/* Inside a host function called from guest code (emulating backends only): exits the current outermost guest_call
 * cleanly with `retval` without unwinding host frames via longjmp. 1 when scheduled, 0 otherwise. */
int guest_cpu_return_now(uint64_t retval);

/* Process-wide stop after a fatal condition: further guest calls are refused and, on emulating backends, no thread
 * resumes guest code after its next host call. Nested callbacks return one level at a time, so host frames unwind
 * normally. Reset only when no guest thread from before the halt remains. */
void guest_cpu_halt(void);
int guest_cpu_halted(void);
void guest_cpu_halt_reset(void);

typedef struct {
    uint32_t trap;
    uint32_t error;
    uint64_t rip;
} GuestFault;
/* trap value when guest code stopped at a hlt outside the backend's return path, or stopped without an exception. */
#define GUEST_FAULT_STOPPED 0xffffffffu
/* trap value when guest code reached the backend's return path with a different stack pointer than the call's. */
#define GUEST_FAULT_UNBALANCED 0xfffffffeu
/* The trap that ended the current thread's last guest_call, if any (cleared by reading it). */
int guest_cpu_take_fault(GuestFault *out);
/* Same as guest_cpu_take_fault, plus the guest register state at the stop (`ctx` may be NULL). */
int guest_cpu_take_fault_context(GuestFault *out, GuestContext *ctx);
/* Async-signal-safe description of a host fault inside translated guest code. Returns bytes written (0 if unrelated). */
size_t guest_cpu_signal_describe(int sig, void *info, void *context, char *out, size_t size);

static inline void *guest_pointer(uint64_t address) { return (void *)(uintptr_t)address; }

#ifdef __cplusplus
}
#endif
#endif
