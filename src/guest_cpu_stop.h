/* SPDX-License-Identifier: GPL-2.0-or-later
 * How an outermost guest_call ended on the FEX backend: through its exit stub, or by a guest trap. */
#ifndef DCP_GUEST_CPU_STOP_H
#define DCP_GUEST_CPU_STOP_H

#include "guest_cpu.h"

#include <stdint.h>

enum { GUEST_TRAP_GP = 13, GUEST_OPCODE_HLT = 0xf4 };

typedef struct {
    int exception; /* the translator left guest code through its fault path */
    uint32_t trap;
    uint32_t error;
    uint64_t rip;
    uint64_t rsp;
    int opcode; /* first byte of the instruction at rip, or -1 when not read */
} GuestStop;

/* FEXCore reports every hlt as #GP(0) at the hlt, exactly like a privileged instruction. The exit stub's hlt is the
 * call's return only at the stub's address, with the stub's return address popped from the call's stack. */
static inline int guest_stop_is_return(const GuestStop *s, uint64_t exit_rip, uint64_t exit_rsp) {
    return s->exception && s->trap == GUEST_TRAP_GP && s->error == 0 && s->opcode == GUEST_OPCODE_HLT &&
           s->rip == exit_rip && s->rsp == exit_rsp;
}

static inline GuestFault guest_stop_fault(const GuestStop *s, uint64_t exit_rip) {
    GuestFault fault;
    fault.rip = s->rip;
    fault.error = s->exception ? s->error : 0;
    if (!s->exception)
        fault.trap = GUEST_FAULT_STOPPED;
    else if (s->trap == GUEST_TRAP_GP && s->error == 0 && s->opcode == GUEST_OPCODE_HLT)
        fault.trap = s->rip == exit_rip ? GUEST_FAULT_UNBALANCED : GUEST_FAULT_STOPPED;
    else
        fault.trap = s->trap;
    return fault;
}

#endif
