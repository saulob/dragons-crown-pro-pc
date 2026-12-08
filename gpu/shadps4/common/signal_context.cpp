// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/arch.h"
#include "common/signal_context.h"

#ifdef _WIN32
#include <windows.h>
#elif defined(__FreeBSD__)
#include <machine/npx.h>
#include <sys/ucontext.h>
#else
#include <sys/ucontext.h>
#endif

#if defined(ARCH_ARM64) && !defined(_WIN32) && !defined(__APPLE__)
#include <asm/sigcontext.h>
#include <cstring>
#endif

namespace Common {

void* GetRip(void* ctx) {
#if defined(_WIN32)
    return (void*)((EXCEPTION_POINTERS*)ctx)->ContextRecord->Rip;
#elif defined(__APPLE__) && defined(ARCH_X86_64)
    return (void*)((ucontext_t*)ctx)->uc_mcontext->__ss.__rip;
#elif defined(__APPLE__) && defined(ARCH_ARM64)
    return (void*)((ucontext_t*)ctx)->uc_mcontext->__ss.__pc;
#elif defined(__FreeBSD__)
    return (void*)((ucontext_t*)ctx)->uc_mcontext.mc_rip;
#elif defined(ARCH_X86_64)
    return (void*)((ucontext_t*)ctx)->uc_mcontext.gregs[REG_RIP];
#elif defined(ARCH_ARM64)
    return (void*)((ucontext_t*)ctx)->uc_mcontext.pc;
#else
#error "Unsupported architecture"
#endif
}

bool IsWriteError(void* ctx) {
#if defined(_WIN32)
    return ((EXCEPTION_POINTERS*)ctx)->ExceptionRecord->ExceptionInformation[0] == 1;
#elif defined(__APPLE__) && defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext->__es.__err & 0x2;
#elif defined(__APPLE__) && defined(ARCH_ARM64)
    return ((ucontext_t*)ctx)->uc_mcontext->__es.__esr & 0x40;
#elif defined(__FreeBSD__) && defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext.mc_err & 0x2;
#elif defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext.gregs[REG_ERR] & 0x2;
#elif defined(ARCH_ARM64)
    // The kernel appends the syndrome register as a record of the signal frame; bit 6 is "write, not read".
    const auto& mcontext = ((ucontext_t*)ctx)->uc_mcontext;
    const auto* records = reinterpret_cast<const unsigned char*>(mcontext.__reserved);
    for (size_t at = 0; at + sizeof(_aarch64_ctx) <= sizeof(mcontext.__reserved);) {
        _aarch64_ctx head;
        std::memcpy(&head, records + at, sizeof(head));
        if (head.magic == ESR_MAGIC && at + sizeof(esr_context) <= sizeof(mcontext.__reserved)) {
            esr_context esr;
            std::memcpy(&esr, records + at, sizeof(esr));
            return (esr.esr & 0x40) != 0;
        }
        if (head.magic == 0 || head.size < sizeof(head)) {
            break;
        }
        at += head.size;
    }
    return false;
#else
#error "Unsupported architecture"
#endif
}

} // namespace Common
