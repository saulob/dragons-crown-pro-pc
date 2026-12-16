/* SPDX-License-Identifier: GPL-2.0-or-later
 * guest_cpu.h on ARM64 hosts built without FEXCore: every guest operation is refused with a reason. */
#include "guest_cpu.h"

#include <stdio.h>
#include <string.h>

GuestCpuBackend guest_cpu_backend(void) { return GUEST_CPU_UNAVAILABLE; }
const char *guest_cpu_backend_name(void) { return "none (FEXCore not built into this package)"; }

int guest_cpu_init(char *error, size_t error_size) {
    if (error && error_size)
        snprintf(error, error_size, "this package was built without FEXCore (tools/build-android.ps1 -Fex)");
    return -1;
}

int guest_cpu_feature(GuestFeature feature) { (void)feature; return 0; }
uintptr_t guest_host_function(const void *fn, const char *name) { (void)fn; (void)name; return 0; }
uint64_t guest_call(uintptr_t entry, const uint64_t *args, unsigned count) { (void)entry; (void)args; (void)count; return 0; }
uint64_t guest_call_xmm(uintptr_t entry, const uint64_t *args, unsigned count, const uint64_t *xmm, unsigned xmm_count) {
    (void)entry; (void)args; (void)count; (void)xmm; (void)xmm_count;
    return 0;
}
uint64_t guest_call_on_stack(uintptr_t entry, const uint64_t *args, unsigned count, void *stack_top) {
    (void)entry; (void)args; (void)count; (void)stack_top;
    return 0;
}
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
void guest_cpu_halt(void) {}
int guest_cpu_halted(void) { return 0; }
void guest_cpu_halt_reset(void) {}
int guest_cpu_take_fault(GuestFault *out) { (void)out; return 0; }
int guest_cpu_take_fault_context(GuestFault *out, GuestContext *ctx) { (void)out; (void)ctx; return 0; }
size_t guest_cpu_signal_describe(int sig, void *info, void *context, char *out, size_t size) {
    (void)sig; (void)info; (void)context; (void)out; (void)size; return 0;
}
