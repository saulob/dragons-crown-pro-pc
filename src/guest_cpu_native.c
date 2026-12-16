/* SPDX-License-Identifier: GPL-2.0-or-later
 * guest_cpu.h on x86-64 hosts: guest code runs natively (adapted from uncharted-android's guest_cpu_native.c). */
#include "guest_cpu.h"

#if defined(__x86_64__) || defined(_M_X64)
#include <cpuid.h>
#include <stdio.h>
#include <string.h>

typedef uint64_t (GUEST_HOST_ABI *GuestFn6)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
/* SysV assigns integer and float arguments separately: six integers in registers, eight doubles in xmm0..7 and the
 * later integers on the stack in order, whatever the prototype interleaves. */
typedef uint64_t (GUEST_HOST_ABI *GuestFnFull)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, double, double,
                                               double, double, double, double, double, double, uint64_t, uint64_t,
                                               uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                               uint64_t);

GuestCpuBackend guest_cpu_backend(void) { return GUEST_CPU_NATIVE; }
const char *guest_cpu_backend_name(void) { return "native x86-64"; }

int guest_cpu_init(char *error, size_t error_size) {
    if (error && error_size) error[0] = 0;
    return 0;
}

static int os_saves_avx(void) {
    uint32_t eax, edx;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    (void)edx;
    return (eax & 6) == 6;
}

int guest_cpu_feature(GuestFeature feature) {
    unsigned a, b, c, d;
    switch (feature) {
    case GUEST_FEATURE_AVX:
        return __get_cpuid(1, &a, &b, &c, &d) && (c & (1u << 28)) && (c & (1u << 27)) && os_saves_avx();
    case GUEST_FEATURE_MOVBE:
        return __get_cpuid(1, &a, &b, &c, &d) && (c & (1u << 22));
    case GUEST_FEATURE_SSE41:
        return __get_cpuid(1, &a, &b, &c, &d) && (c & (1u << 19));
    case GUEST_FEATURE_BMI1:
        return __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & (1u << 3));
    case GUEST_FEATURE_LZCNT:
        return __get_cpuid(0x80000001u, &a, &b, &c, &d) && (c & (1u << 5));
    case GUEST_FEATURE_CONTAINED_FAULTS:
        return 0;
    }
    return 0;
}

uintptr_t guest_host_function(const void *fn, const char *name) {
    (void)name;
    return (uintptr_t)fn;
}

/* Native guest frames cannot be redirected: a halt only refuses new guest calls. */
static int g_halted;
void guest_cpu_halt(void) { __atomic_store_n(&g_halted, 1, __ATOMIC_RELEASE); }
int guest_cpu_halted(void) { return __atomic_load_n(&g_halted, __ATOMIC_ACQUIRE); }
void guest_cpu_halt_reset(void) { __atomic_store_n(&g_halted, 0, __ATOMIC_RELEASE); }

uint64_t guest_call(uintptr_t entry, const uint64_t *args, unsigned count) {
    if (guest_cpu_halted()) return 0;
    if (count > 6) return guest_call_xmm(entry, args, count, NULL, 0);
    uint64_t a[6] = {0};
    for (unsigned i = 0; i < count && i < 6; ++i) a[i] = args[i];
    return ((GuestFn6)entry)(a[0], a[1], a[2], a[3], a[4], a[5]);
}

uint64_t guest_call_xmm(uintptr_t entry, const uint64_t *args, unsigned count, const uint64_t *xmm, unsigned xmm_count) {
    if (guest_cpu_halted() || count > GUEST_CALL_MAX_ARGS || xmm_count > GUEST_CALL_MAX_XMM) return 0;
    uint64_t a[GUEST_CALL_MAX_ARGS] = {0};
    double d[GUEST_CALL_MAX_XMM] = {0};
    for (unsigned i = 0; i < count; ++i) a[i] = args[i];
    for (unsigned i = 0; i < xmm_count; ++i) memcpy(&d[i], &xmm[i], sizeof(d[i]));
    return ((GuestFnFull)entry)(a[0], a[1], a[2], a[3], a[4], a[5], d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], a[6],
                                a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15]);
}

/* The loader enters the guest main thread with its own enter_on_stack; this backend keeps the host stack. */
uint64_t guest_call_on_stack(uintptr_t entry, const uint64_t *args, unsigned count, void *stack_top) {
    (void)stack_top;
    return guest_call(entry, args, count);
}

/* runtime_thread.c installs the TCB (arch_prctl or a TEB slot) on x86-64. */
void guest_set_gs_base(uint64_t base) { (void)base; }
void guest_set_stack(void *stack_top) { (void)stack_top; }
void guest_cpu_thread_exit(void) {}
void guest_cpu_stats(GuestCpuStats *out) { memset(out, 0, sizeof(*out)); }
void guest_cpu_call_info(uint64_t *stack_low, uint64_t *stack_high, uint64_t *return_address) {
    *stack_low = *stack_high = *return_address = 0;
}
void guest_cpu_invalidate_code(uint64_t address, uint64_t size) { (void)address; (void)size; }
int guest_cpu_signal(int sig, void *info, void *context) { (void)sig; (void)info; (void)context; return 0; }
int guest_context_get(GuestContext *out) { (void)out; return 0; }
int guest_context_set(const GuestContext *in) { (void)in; return 0; }
int guest_cpu_return_now(uint64_t retval) { (void)retval; return 0; }
int guest_cpu_take_fault(GuestFault *out) { (void)out; return 0; }
int guest_cpu_take_fault_context(GuestFault *out, GuestContext *ctx) { (void)out; (void)ctx; return 0; }
size_t guest_cpu_signal_describe(int sig, void *info, void *context, char *out, size_t size) {
    (void)sig; (void)info; (void)context; (void)out; (void)size; return 0;
}
#endif
