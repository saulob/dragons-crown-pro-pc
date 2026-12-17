/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "guest_selftest.h"

#include "guest_cpu.h"

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#endif

/* System V x86-64: arguments in rdi, rsi, rdx; result in rax. */
static const uint8_t k_integer[] = {
    0x48, 0x89, 0xf8,                   /* mov rax, rdi */
    0x48, 0x0f, 0xaf, 0xc6,             /* imul rax, rsi */
    0x48, 0x05, 0x34, 0x12, 0x00, 0x00, /* add rax, 0x1234 */
    0x48, 0x31, 0xf8,                   /* xor rax, rdi */
    0x48, 0xc1, 0xe0, 0x03,             /* shl rax, 3 */
    0x48, 0x29, 0xf0,                   /* sub rax, rsi */
    0xc3,
};
static const uint8_t k_calls[] = {
    0x53, 0x41, 0x54,                   /* push rbx ; push r12 */
    0x48, 0x89, 0xfb, 0x49, 0x89, 0xf4, /* mov rbx, rdi ; mov r12, rsi */
    0xe8, 0x08, 0x00, 0x00, 0x00,       /* call clobber */
    0x4a, 0x8d, 0x04, 0x23,             /* lea rax, [rbx + r12] */
    0x41, 0x5c, 0x5b, 0xc3,             /* pop r12 ; pop rbx ; ret */
    /* clobber: changes rbx, r12 and rax but restores the callee-saved ones */
    0x53, 0x41, 0x54,
    0x48, 0xc7, 0xc3, 0xad, 0xde, 0x00, 0x00, /* mov rbx, 0xdead */
    0x49, 0xc7, 0xc4, 0xef, 0xbe, 0x00, 0x00, /* mov r12, 0xbeef */
    0x4c, 0x01, 0xe3, 0x48, 0x89, 0xd8,       /* add rbx, r12 ; mov rax, rbx */
    0x41, 0x5c, 0x5b, 0xc3,
};
static const uint8_t k_stack[] = {
    0x6a, 0x11, 0x57, 0x59, 0x5a, /* push 0x11 ; push rdi ; pop rcx ; pop rdx */
    0x48, 0x8d, 0x04, 0x4a,       /* lea rax, [rdx + rcx*2] */
    0xc3,
};
static const uint8_t k_loop[] = {
    0x31, 0xc0, 0x48, 0x85, 0xff, 0x74, 0x08, /* xor eax, eax ; test rdi, rdi ; jz done */
    0x48, 0x01, 0xf8, 0x48, 0xff, 0xcf,       /* add rax, rdi ; dec rdi */
    0x75, 0xf8, 0xc3,                         /* jnz add ; done: ret */
};
static const uint8_t k_signed_max[] = {
    0x48, 0x89, 0xf8, 0x48, 0x39, 0xf7, /* mov rax, rdi ; cmp rdi, rsi */
    0x7d, 0x03, 0x48, 0x89, 0xf0, 0xc3, /* jge done ; mov rax, rsi ; done: ret */
};
static const uint8_t k_indirect[] = {
    0x48, 0x8d, 0x05, 0x07, 0x00, 0x00, 0x00, /* lea rax, [rip + triple] */
    0xff, 0xd0, 0x48, 0x83, 0xc0, 0x07, 0xc3, /* call rax ; add rax, 7 ; ret */
    0x48, 0x8d, 0x04, 0x7f, 0xc3,             /* triple: lea rax, [rdi + rdi*2] ; ret */
};
static const uint8_t k_triple[] = {0x48, 0x8d, 0x04, 0x7f, 0xc3};
static const uint8_t k_memory[] = {
    0x48, 0x89, 0x37,                         /* mov [rdi], rsi */
    0xc7, 0x47, 0x08, 0x5a, 0x5a, 0x5a, 0x5a, /* mov dword [rdi + 8], 0x5a5a5a5a */
    0xc6, 0x47, 0x0c, 0x7f,                   /* mov byte [rdi + 12], 0x7f */
    0x48, 0x8b, 0x07, 0x48, 0x8b, 0x4f, 0x08, /* mov rax, [rdi] ; mov rcx, [rdi + 8] */
    0x48, 0x31, 0xc8, 0xc3,                   /* xor rax, rcx ; ret */
};
static const uint8_t k_double[] = {
    0xf2, 0x48, 0x0f, 0x2a, 0xc7,                               /* cvtsi2sd xmm0, rdi */
    0xf2, 0x48, 0x0f, 0x2a, 0xce,                               /* cvtsi2sd xmm1, rsi */
    0x48, 0xb8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf8, 0x3f, /* mov rax, 1.5 */
    0x66, 0x48, 0x0f, 0x6e, 0xd0, 0xf2, 0x0f, 0x59, 0xc2,       /* movq xmm2, rax ; mulsd xmm0, xmm2 */
    0x48, 0xb8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x40, /* mov rax, 4.0 */
    0x66, 0x48, 0x0f, 0x6e, 0xd0, 0xf2, 0x0f, 0x5e, 0xca,       /* movq xmm2, rax ; divsd xmm1, xmm2 */
    0xf2, 0x0f, 0x58, 0xc1, 0xf2, 0x0f, 0x51, 0xc0,             /* addsd xmm0, xmm1 ; sqrtsd xmm0, xmm0 */
    0x66, 0x48, 0x0f, 0x7e, 0xc0, 0xc3,                         /* movq rax, xmm0 ; ret */
};
static const uint8_t k_sse41[] = {
    0xf3, 0x0f, 0x6f, 0x07, 0xf3, 0x0f, 0x6f, 0x4f, 0x10, /* movdqu xmm0, [rdi] ; movdqu xmm1, [rdi + 16] */
    0x66, 0x0f, 0xfe, 0xc1,                               /* paddd xmm0, xmm1 */
    0x66, 0x0f, 0x38, 0x40, 0xc1,                         /* pmulld xmm0, xmm1 */
    0x66, 0x0f, 0x70, 0xc0, 0x1b,                         /* pshufd xmm0, xmm0, 0x1b */
    0xf3, 0x0f, 0x7f, 0x47, 0x20,                         /* movdqu [rdi + 32], xmm0 */
    0x31, 0xc0, 0xc3,
};
static const uint8_t k_avx[] = {
    0xc5, 0xfc, 0x10, 0x07, 0xc5, 0xfc, 0x10, 0x4f, 0x20, /* vmovups ymm0, [rdi] ; vmovups ymm1, [rdi + 32] */
    0xc5, 0xfc, 0x58, 0xd1, 0xc5, 0xec, 0x59, 0xd1,       /* vaddps ymm2, ymm0, ymm1 ; vmulps ymm2, ymm2, ymm1 */
    0xc4, 0xe3, 0x6d, 0x06, 0xd2, 0x01,                   /* vperm2f128 ymm2, ymm2, ymm2, 1 */
    0xc5, 0xfc, 0x11, 0x57, 0x40, 0xc5, 0xf8, 0x77,       /* vmovups [rdi + 64], ymm2 ; vzeroupper */
    0x31, 0xc0, 0xc3,
};
static const uint8_t k_movbe[] = {
    0x48, 0x0f, 0x38, 0xf0, 0x07, /* movbe rax, [rdi] */
    0x0f, 0x38, 0xf1, 0x47, 0x08, /* movbe [rdi + 8], eax */
    0xc3,
};
static const uint8_t k_lzcnt[] = {0xf3, 0x48, 0x0f, 0xbd, 0xc7, 0xc3}; /* lzcnt rax, rdi */
static const uint8_t k_bmi1[] = {
    0xc4, 0xe2, 0xc0, 0xf2, 0xc6,       /* andn rax, rdi, rsi */
    0xc4, 0xe2, 0xf0, 0xf3, 0xc8,       /* blsr rcx, rax */
    0xf3, 0x48, 0x0f, 0xbc, 0xd1,       /* tzcnt rdx, rcx */
    0x41, 0xb8, 0x04, 0x08, 0x00, 0x00, /* mov r8d, 0x804 (start 4, length 8) */
    0xc4, 0xe2, 0xb8, 0xf7, 0xc1,       /* bextr rax, rcx, r8 */
    0x48, 0x01, 0xd0, 0xc3,             /* add rax, rdx ; ret */
};
static const uint8_t k_x87[] = {
    0xdd, 0x07, 0xdd, 0x47, 0x08, 0xde, 0xc9, /* fld qword [rdi] ; fld qword [rdi + 8] ; fmulp */
    0xd9, 0xe8, 0xde, 0xc1, 0xd9, 0xfa,       /* fld1 ; faddp ; fsqrt */
    0xdd, 0x57, 0x10, 0xdf, 0x7f, 0x18,       /* fst qword [rdi + 16] ; fistp qword [rdi + 24] */
    0x48, 0x8b, 0x47, 0x18, 0xc3,             /* mov rax, [rdi + 24] ; ret */
};
/* rdi = host function, rsi = a: returns fn(a, 3) + a */
static const uint8_t k_call_host[] = {
    0x53, 0x48, 0x89, 0xf3, 0x48, 0x89, 0xf8, /* push rbx ; mov rbx, rsi ; mov rax, rdi */
    0x48, 0x89, 0xf7,                         /* mov rdi, rsi */
    0x48, 0xc7, 0xc6, 0x03, 0x00, 0x00, 0x00, /* mov rsi, 3 */
    0xff, 0xd0, 0x48, 0x01, 0xd8, 0x5b, 0xc3, /* call rax ; add rax, rbx ; pop rbx ; ret */
};
/* rdi = host function, rsi = double bits, rdx = k: returns the bits of fn(x, k) */
static const uint8_t k_call_host_fp[] = {
    0x66, 0x48, 0x0f, 0x6e, 0xc6,       /* movq xmm0, rsi */
    0x48, 0x89, 0xf8, 0x48, 0x89, 0xd7, /* mov rax, rdi ; mov rdi, rdx */
    0x48, 0x83, 0xec, 0x08, 0xff, 0xd0, /* sub rsp, 8 ; call rax */
    0x48, 0x83, 0xc4, 0x08,             /* add rsp, 8 */
    0x66, 0x48, 0x0f, 0x7e, 0xc0, 0xc3, /* movq rax, xmm0 ; ret */
};
static const uint8_t k_hlt[] = {0xb8, 0x01, 0x00, 0x00, 0x00, 0xf4, 0xc3}; /* mov eax, 1 ; hlt ; ret */
static const uint8_t k_cli[] = {0xb8, 0x02, 0x00, 0x00, 0x00, 0xfa, 0xc3}; /* mov eax, 2 ; cli ; ret */
static const uint8_t k_unbalanced[] = {0xff, 0x34, 0x24, 0xc3};             /* push qword [rsp] ; ret */
static const uint8_t k_rdtsc[] = {
    0x0f, 0x31, 0x48, 0xc1, 0xe2, 0x20, /* rdtsc ; shl rdx, 32 */
    0x48, 0x09, 0xd0, 0xc3,             /* or rax, rdx ; ret */
};
static const uint8_t k_cpuid[] = {
    0x53, 0xb8, 0x01, 0x00, 0x00, 0x00, /* push rbx ; mov eax, 1 */
    0x0f, 0xa2, 0x89, 0xc8, 0x5b, 0xc3, /* cpuid ; mov eax, ecx ; pop rbx ; ret */
};
static const uint8_t k_xadd[] = {
    0xf0, 0x48, 0x0f, 0xc1, 0x37, /* lock xadd [rdi], rsi */
    0x48, 0x89, 0xf0, 0xc3,       /* mov rax, rsi ; ret */
};
/* rdi = host_sum10: calls host_sum10(1..10) with 6 register + 4 stack arguments (SysV). */
static const uint8_t k_call_host_stack[] = {
    0x48, 0x89, 0xf8,                               /* mov rax, rdi */
    0x48, 0x83, 0xec, 0x28,                         /* sub rsp, 40 (16-byte aligned before call) */
    0x48, 0xc7, 0x04, 0x24, 0x07, 0x00, 0x00, 0x00, /* mov qword [rsp], 7 */
    0x48, 0xc7, 0x44, 0x24, 0x08, 0x08, 0x00, 0x00, 0x00, /* mov qword [rsp+8], 8 */
    0x48, 0xc7, 0x44, 0x24, 0x10, 0x09, 0x00, 0x00, 0x00, /* mov qword [rsp+16], 9 */
    0x48, 0xc7, 0x44, 0x24, 0x18, 0x0a, 0x00, 0x00, 0x00, /* mov qword [rsp+24], 10 */
    0xbf, 0x01, 0x00, 0x00, 0x00,                   /* mov edi, 1 */
    0xbe, 0x02, 0x00, 0x00, 0x00,                   /* mov esi, 2 */
    0xba, 0x03, 0x00, 0x00, 0x00,                   /* mov edx, 3 */
    0xb9, 0x04, 0x00, 0x00, 0x00,                   /* mov ecx, 4 */
    0x41, 0xb8, 0x05, 0x00, 0x00, 0x00,             /* mov r8d, 5 */
    0x41, 0xb9, 0x06, 0x00, 0x00, 0x00,             /* mov r9d, 6 */
    0xff, 0xd0,                                     /* call rax */
    0x48, 0x83, 0xc4, 0x28,                         /* add rsp, 40 */
    0xc3,                                           /* ret */
};
static const uint8_t k_tls_read[] = {
    0x65, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00, /* mov rax, gs:[0] */
    0x64, 0x48, 0x03, 0x04, 0x25, 0x08, 0x00, 0x00, 0x00, /* add rax, fs:[8] */
    0xc3,                                                 /* ret */
};
/* rdi = host_return_now, rsi = value: unwinds inside host call; ud2 proves guest never resumes past it. */
static const uint8_t k_return_now[] = {
    0x48, 0x89, 0xf8,       /* mov rax, rdi */
    0x48, 0x89, 0xf7,       /* mov rdi, rsi */
    0x48, 0x83, 0xec, 0x08, /* sub rsp, 8 */
    0xff, 0xd0,             /* call rax */
    0x0f, 0x0b,             /* ud2 */
};
/* rdi = host function, rsi = argument, rdx = n: calls fn(arg) n times, then returns 1. */
static const uint8_t k_host_loop[] = {
    0x53, 0x41, 0x54, 0x41, 0x55,                         /* push rbx ; push r12 ; push r13 */
    0x48, 0x89, 0xfb, 0x49, 0x89, 0xf4, 0x49, 0x89, 0xd5, /* mov rbx, rdi ; mov r12, rsi ; mov r13, rdx */
    0x4c, 0x89, 0xe7, 0xff, 0xd3,                         /* again: mov rdi, r12 ; call rbx */
    0x49, 0xff, 0xcd, 0x75, 0xf6,                         /* dec r13 ; jnz again */
    0xb8, 0x01, 0x00, 0x00, 0x00,                         /* mov eax, 1 */
    0x41, 0x5d, 0x41, 0x5c, 0x5b, 0xc3,
};
/* f(a0..a7, float x in xmm0, double y in xmm1), a6 and a7 on the stack: a0 + 2a1 + ... + 8a7 + 9(int)x + 10(int)y,
 * plus (entry rsp & 15) << 40, which SysV makes 8. */
static const uint8_t k_mixed_args[] = {
    0x48, 0x89, 0xf8,                   /* mov rax, rdi */
    0x48, 0x8d, 0x04, 0x70,             /* lea rax, [rax + rsi*2] */
    0x48, 0x6b, 0xd2, 0x03,             /* imul rdx, rdx, 3 */
    0x48, 0x01, 0xd0,                   /* add rax, rdx */
    0x48, 0x8d, 0x04, 0x88,             /* lea rax, [rax + rcx*4] */
    0x4d, 0x6b, 0xc0, 0x05,             /* imul r8, r8, 5 */
    0x4c, 0x01, 0xc0,                   /* add rax, r8 */
    0x4d, 0x6b, 0xc9, 0x06,             /* imul r9, r9, 6 */
    0x4c, 0x01, 0xc8,                   /* add rax, r9 */
    0x48, 0x8b, 0x54, 0x24, 0x08,       /* mov rdx, [rsp + 8] */
    0x48, 0x6b, 0xd2, 0x07,             /* imul rdx, rdx, 7 */
    0x48, 0x01, 0xd0,                   /* add rax, rdx */
    0x48, 0x8b, 0x54, 0x24, 0x10,       /* mov rdx, [rsp + 16] */
    0x48, 0x8d, 0x04, 0xd0,             /* lea rax, [rax + rdx*8] */
    0xf3, 0x48, 0x0f, 0x2c, 0xd0,       /* cvttss2si rdx, xmm0 */
    0x48, 0x6b, 0xd2, 0x09,             /* imul rdx, rdx, 9 */
    0x48, 0x01, 0xd0,                   /* add rax, rdx */
    0xf2, 0x48, 0x0f, 0x2c, 0xd1,       /* cvttsd2si rdx, xmm1 */
    0x48, 0x6b, 0xd2, 0x0a,             /* imul rdx, rdx, 10 */
    0x48, 0x01, 0xd0,                   /* add rax, rdx */
    0x48, 0x89, 0xe2, 0x83, 0xe2, 0x0f, /* mov rdx, rsp ; and edx, 15 */
    0x48, 0xc1, 0xe2, 0x28,             /* shl rdx, 40 */
    0x48, 0x01, 0xd0, 0xc3,             /* add rax, rdx ; ret */
};

enum {
    R_INTEGER, R_CALLS, R_STACK, R_LOOP, R_SIGNED_MAX, R_INDIRECT, R_TRIPLE, R_MEMORY, R_DOUBLE, R_SSE41, R_AVX,
    R_MOVBE, R_LZCNT, R_BMI1, R_X87, R_CALL_HOST, R_CALL_HOST_FP, R_HLT, R_RDTSC, R_CPUID, R_XADD,
    R_CLI, R_UNBALANCED, R_CALL_HOST_STACK, R_TLS_READ, R_RETURN_NOW, R_HOST_LOOP, R_MIXED_ARGS, R_COUNT
};
static const struct {
    const uint8_t *bytes;
    size_t size;
} k_routines[R_COUNT] = {
    [R_INTEGER] = {k_integer, sizeof(k_integer)},       [R_CALLS] = {k_calls, sizeof(k_calls)},
    [R_STACK] = {k_stack, sizeof(k_stack)},             [R_LOOP] = {k_loop, sizeof(k_loop)},
    [R_SIGNED_MAX] = {k_signed_max, sizeof(k_signed_max)}, [R_INDIRECT] = {k_indirect, sizeof(k_indirect)},
    [R_TRIPLE] = {k_triple, sizeof(k_triple)},          [R_MEMORY] = {k_memory, sizeof(k_memory)},
    [R_DOUBLE] = {k_double, sizeof(k_double)},          [R_SSE41] = {k_sse41, sizeof(k_sse41)},
    [R_AVX] = {k_avx, sizeof(k_avx)},                   [R_MOVBE] = {k_movbe, sizeof(k_movbe)},
    [R_LZCNT] = {k_lzcnt, sizeof(k_lzcnt)},             [R_BMI1] = {k_bmi1, sizeof(k_bmi1)},
    [R_X87] = {k_x87, sizeof(k_x87)},                   [R_CALL_HOST] = {k_call_host, sizeof(k_call_host)},
    [R_CALL_HOST_FP] = {k_call_host_fp, sizeof(k_call_host_fp)}, [R_HLT] = {k_hlt, sizeof(k_hlt)},
    [R_RDTSC] = {k_rdtsc, sizeof(k_rdtsc)},             [R_CPUID] = {k_cpuid, sizeof(k_cpuid)},
    [R_XADD] = {k_xadd, sizeof(k_xadd)},                [R_CLI] = {k_cli, sizeof(k_cli)},
    [R_UNBALANCED] = {k_unbalanced, sizeof(k_unbalanced)},
    [R_CALL_HOST_STACK] = {k_call_host_stack, sizeof(k_call_host_stack)},
    [R_TLS_READ] = {k_tls_read, sizeof(k_tls_read)},
    [R_RETURN_NOW] = {k_return_now, sizeof(k_return_now)},
    [R_HOST_LOOP] = {k_host_loop, sizeof(k_host_loop)},
    [R_MIXED_ARGS] = {k_mixed_args, sizeof(k_mixed_args)},
};

enum { SLOT = 128, CODE_SIZE = 4096 };
static uintptr_t g_entry[R_COUNT];

static uint8_t *code_alloc(void) {
#ifdef _WIN32
    return VirtualAlloc(NULL, CODE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *p = mmap(NULL, CODE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
#endif
}

static int code_seal(uint8_t *code) {
#ifdef _WIN32
    DWORD old;
    if (!VirtualProtect(code, CODE_SIZE, PAGE_EXECUTE_READ, &old)) return -1;
    FlushInstructionCache(GetCurrentProcess(), code, CODE_SIZE);
    return 0;
#else
    return mprotect(code, CODE_SIZE, PROT_READ | PROT_EXEC);
#endif
}

static int code_unseal(uint8_t *code) {
#ifdef _WIN32
    DWORD old;
    return VirtualProtect(code, CODE_SIZE, PAGE_READWRITE, &old) ? 0 : -1;
#else
    return mprotect(code, CODE_SIZE, PROT_READ | PROT_WRITE);
#endif
}

static void code_free(uint8_t *code) {
    guest_cpu_invalidate_code((uint64_t)(uintptr_t)code, CODE_SIZE);
#ifdef _WIN32
    VirtualFree(code, 0, MEM_RELEASE);
#else
    munmap(code, CODE_SIZE);
#endif
}

typedef struct {
    char *buf;
    size_t size, used;
    GuestSelfTestSummary *summary;
} Report;

enum { PASS, FAIL, SKIP };

__attribute__((format(printf, 4, 5))) static void emit(Report *r, int status, const char *name, const char *fmt, ...) {
    static const char *const labels[] = {"PASS", "FAIL", "SKIP"};
    if (status == PASS) r->summary->passed++;
    else if (status == FAIL) r->summary->failed++;
    else r->summary->skipped++;
    if (r->used >= r->size) return;
    int n = snprintf(r->buf + r->used, r->size - r->used, "%s  %-26s ", labels[status], name);
    if (n > 0) r->used += (size_t)n < r->size - r->used ? (size_t)n : r->size - r->used - 1;
    va_list ap;
    va_start(ap, fmt);
    n = vsnprintf(r->buf + r->used, r->size - r->used, fmt, ap);
    va_end(ap);
    if (n > 0) r->used += (size_t)n < r->size - r->used ? (size_t)n : r->size - r->used - 1;
    n = snprintf(r->buf + r->used, r->size - r->used, "\n");
    if (n > 0) r->used += (size_t)n < r->size - r->used ? (size_t)n : r->size - r->used - 1;
}

static GuestFault g_fault;
static int g_faulted;

static uint64_t run(int routine, uint64_t a0, uint64_t a1, uint64_t a2) {
    const uint64_t args[3] = {a0, a1, a2};
    const uint64_t result = guest_call(g_entry[routine], args, 3);
    g_faulted = guest_cpu_take_fault(&g_fault);
    return result;
}

/* Reports a result against its model; an unexpected guest trap is a failure on its own. */
__attribute__((format(printf, 4, 5))) static void check(Report *r, const char *name, int ok, const char *fmt, ...) {
    char detail[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    if (g_faulted)
        emit(r, FAIL, name, "guest trap %#x (error %#x) at %#llx; %s", g_fault.trap, g_fault.error,
             (unsigned long long)g_fault.rip, detail);
    else
        emit(r, ok ? PASS : FAIL, name, "%s", detail);
}

static uint64_t GUEST_HOST_ABI host_mix(uint64_t a, uint64_t b) { return a * 7 + b; }
static double GUEST_HOST_ABI host_scale(double x, uint64_t k) { return x * (double)k + 0.5; }
static uint64_t GUEST_HOST_ABI host_nested(uint64_t a, uint64_t b) {
    const uint64_t args[1] = {a};
    return guest_call(g_entry[R_TRIPLE], args, 1) + b;
}
static uint64_t GUEST_HOST_ABI host_sum10(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                                          uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9) {
    return a0 + a1 * 2 + a2 * 3 + a3 * 4 + a4 * 5 + a5 * 6 + a6 * 7 + a7 * 8 + a8 * 9 + a9 * 10;
}
static const uint64_t k_mixed_ints[8] = {1, 2, 3, 4, 5, 6, 7, 8};
static uint64_t mixed_call(void) {
    const float x = 2.75f;
    const double y = -3.5;
    uint64_t xmm[2] = {0, 0};
    memcpy(&xmm[0], &x, sizeof(x));
    memcpy(&xmm[1], &y, sizeof(y));
    return guest_call_xmm(g_entry[R_MIXED_ARGS], k_mixed_ints, 8, xmm, 2);
}
static uint64_t model_mixed(void) {
    uint64_t sum = 0;
    for (int i = 0; i < 8; ++i) sum += k_mixed_ints[i] * (uint64_t)(i + 1);
    return sum + 9 * 2 + (uint64_t)(10 * -3) + (8ull << 40);
}
static uint64_t GUEST_HOST_ABI host_nested_mixed(uint64_t a, uint64_t b) {
    (void)a;
    (void)b;
    return mixed_call();
}
static uint64_t GUEST_HOST_ABI host_return_now(uint64_t value) {
    guest_cpu_return_now(value);
    return 0;
}

static uint64_t double_bits(double d) {
    uint64_t u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static uint64_t model_integer(uint64_t a, uint64_t b) { return (((a * b + 0x1234) ^ a) << 3) - b; }

static uint64_t model_bmi1(uint64_t a, uint64_t b) {
    const uint64_t x = ~a & b;
    const uint64_t y = x & (x - 1);
    unsigned tz = 64;
    if (y) {
        tz = 0;
        while (!((y >> tz) & 1)) tz++;
    }
    return ((y >> 4) & 0xff) + tz;
}

static void test_scalar(Report *r) {
    static const uint64_t pairs[][2] = {{3, 5}, {0x123456789ull, 0xfedcbaull}, {(uint64_t)-7, 11}};
    int ok = 1;
    uint64_t got = 0, want = 0;
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]) && ok; ++i) {
        got = run(R_INTEGER, pairs[i][0], pairs[i][1], 0);
        want = model_integer(pairs[i][0], pairs[i][1]);
        ok = got == want && !g_faulted;
    }
    check(r, "integer arithmetic", ok, "mov/imul/add/xor/shl/sub: %#llx (expected %#llx)", (unsigned long long)got,
          (unsigned long long)want);

    got = run(R_CALLS, 40, 2, 0);
    check(r, "register preservation", got == 42, "rbx/r12 across a direct call: %llu (expected 42)",
          (unsigned long long)got);

    got = run(R_STACK, 0x1000, 0, 0);
    check(r, "stack push/pop", got == 0x2011, "%#llx (expected 0x2011)", (unsigned long long)got);

    const uint64_t sum = run(R_LOOP, 100, 0, 0);
    const int faulted = g_faulted;
    const uint64_t zero = run(R_LOOP, 0, 0, 0);
    g_faulted |= faulted;
    check(r, "branches (loop)", sum == 5050 && zero == 0, "sum 1..100 = %llu, empty = %llu", (unsigned long long)sum,
          (unsigned long long)zero);

    const uint64_t m1 = run(R_SIGNED_MAX, (uint64_t)-5, 3, 0);
    const uint64_t m2 = run(R_SIGNED_MAX, 9, (uint64_t)-2, 0);
    check(r, "branches (signed compare)", m1 == 3 && m2 == 9, "max(-5,3) = %lld, max(9,-2) = %lld", (long long)m1,
          (long long)m2);

    got = run(R_INDIRECT, 14, 0, 0);
    check(r, "indirect call", got == 49, "rip-relative lea + call rax: %llu (expected 49)", (unsigned long long)got);

    uint8_t buf[16];
    memset(buf, 0x11, sizeof(buf));
    const uint64_t v = 0x0123456789abcdefull;
    got = run(R_MEMORY, (uint64_t)(uintptr_t)buf, v, 0);
    uint64_t lo, hi;
    memcpy(&lo, buf, 8);
    memcpy(&hi, buf + 8, 8);
    want = v ^ 0x1111117f5a5a5a5aull;
    check(r, "memory load/store", got == want && lo == v && hi == 0x1111117f5a5a5a5aull,
          "qword/dword/byte stores: %#llx (expected %#llx)", (unsigned long long)got, (unsigned long long)want);
}

static void test_float(Report *r) {
    volatile double a = 1000.0, b = 37.0;
    double x = a * 1.5;
    const double y = b / 4.0;
    x = x + y;
    const uint64_t want = double_bits(sqrt(x));
    const uint64_t got = run(R_DOUBLE, 1000, 37, 0);
    check(r, "scalar double (SSE2)", got == want, "cvtsi2sd/mulsd/divsd/addsd/sqrtsd: %#llx (expected %#llx)",
          (unsigned long long)got, (unsigned long long)want);

    if (!guest_cpu_feature(GUEST_FEATURE_SSE41)) {
        emit(r, SKIP, "SSE4.1 vector", "the guest CPU backend does not offer SSE4.1");
    } else {
        uint32_t buf[12] = {1, 2, 3, 4, 5, (uint32_t)-6, 7, 0x10000};
        uint32_t want4[4];
        for (int i = 0; i < 4; ++i) want4[3 - i] = (buf[i] + buf[4 + i]) * buf[4 + i];
        run(R_SSE41, (uint64_t)(uintptr_t)buf, 0, 0);
        check(r, "SSE4.1 vector", memcmp(buf + 8, want4, sizeof(want4)) == 0,
              "paddd/pmulld/pshufd: %08x %08x %08x %08x", buf[8], buf[9], buf[10], buf[11]);
    }

    if (!guest_cpu_feature(GUEST_FEATURE_AVX)) {
        emit(r, SKIP, "AVX 256-bit", "the guest CPU backend does not offer AVX");
    } else {
        float buf[24];
        float want8[8], res[8];
        for (int i = 0; i < 8; ++i) {
            buf[i] = (float)(i + 1);
            buf[8 + i] = 0.5f * (float)(i + 2);
        }
        for (int i = 0; i < 8; ++i) res[i] = (buf[i] + buf[8 + i]) * buf[8 + i];
        for (int i = 0; i < 8; ++i) want8[i] = res[(i + 4) % 8];
        run(R_AVX, (uint64_t)(uintptr_t)buf, 0, 0);
        check(r, "AVX 256-bit", memcmp(buf + 16, want8, sizeof(want8)) == 0,
              "vaddps/vmulps/vperm2f128: %g %g ... %g (expected %g %g ... %g)", buf[16], buf[17], buf[23], want8[0],
              want8[1], want8[7]);
    }

    double fbuf[4] = {6.0, 8.0, 0.0, 0.0};
    const uint64_t got87 = run(R_X87, (uint64_t)(uintptr_t)fbuf, 0, 0);
    check(r, "x87", got87 == 7 && fbuf[2] == 7.0, "fld/fmulp/fld1/faddp/fsqrt/fistp: %llu, %g (expected 7)",
          (unsigned long long)got87, fbuf[2]);
}

static void test_census(Report *r) {
    if (!guest_cpu_feature(GUEST_FEATURE_MOVBE)) {
        emit(r, SKIP, "MOVBE", "the guest CPU backend does not offer MOVBE");
    } else {
        uint64_t buf[2] = {0x0102030405060708ull, 0};
        const uint64_t got = run(R_MOVBE, (uint64_t)(uintptr_t)buf, 0, 0);
        check(r, "MOVBE", got == 0x0807060504030201ull && buf[1] == 0x01020304ull,
              "load %#llx, store %#llx", (unsigned long long)got, (unsigned long long)buf[1]);
    }

    if (!guest_cpu_feature(GUEST_FEATURE_LZCNT)) {
        emit(r, SKIP, "LZCNT", "the guest CPU backend does not offer LZCNT");
    } else {
        const uint64_t a = run(R_LZCNT, 1, 0, 0);
        int faulted = g_faulted;
        const uint64_t b = run(R_LZCNT, 0, 0, 0);
        faulted |= g_faulted;
        const uint64_t c = run(R_LZCNT, 0x00f0000000000000ull, 0, 0);
        g_faulted |= faulted;
        check(r, "LZCNT", a == 63 && b == 64 && c == 8, "lzcnt(1) = %llu, lzcnt(0) = %llu, lzcnt(2^55..) = %llu",
              (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
    }

    if (!guest_cpu_feature(GUEST_FEATURE_BMI1)) {
        emit(r, SKIP, "BMI1", "the guest CPU backend does not offer BMI1");
    } else {
        const uint64_t a = 0x0f0full, b = 0xfff0f0ull;
        const uint64_t got = run(R_BMI1, a, b, 0);
        const uint64_t want = model_bmi1(a, b);
        check(r, "BMI1", got == want, "andn/blsr/tzcnt/bextr: %#llx (expected %#llx)", (unsigned long long)got,
              (unsigned long long)want);
    }

    uint64_t value = 100;
    const uint64_t old = run(R_XADD, (uint64_t)(uintptr_t)&value, 23, 0);
    check(r, "lock xadd", old == 100 && value == 123, "old %llu, new %llu (expected 100, 123)",
          (unsigned long long)old, (unsigned long long)value);

    const uint64_t t1 = run(R_RDTSC, 0, 0, 0);
    int faulted = g_faulted;
    const uint64_t t2 = run(R_RDTSC, 0, 0, 0);
    g_faulted |= faulted;
    check(r, "rdtsc", t1 != 0 && t2 >= t1, "%llu then %llu", (unsigned long long)t1, (unsigned long long)t2);

    const uint64_t ecx = run(R_CPUID, 0, 0, 0);
    const int sse41 = (int)((ecx >> 19) & 1), movbe = (int)((ecx >> 22) & 1);
    check(r, "cpuid leaf 1", sse41 == !!guest_cpu_feature(GUEST_FEATURE_SSE41) &&
                                 movbe == !!guest_cpu_feature(GUEST_FEATURE_MOVBE),
          "ecx %#llx: SSE4.1 %d, MOVBE %d (must match the backend's feature report)", (unsigned long long)ecx, sse41,
          movbe);
}

static void test_calls(Report *r) {
    const uintptr_t mix = guest_host_function((const void *)host_mix, "host_mix");
    const uintptr_t scale = guest_host_function((const void *)host_scale, "host_scale");
    const uintptr_t nested = guest_host_function((const void *)host_nested, "host_nested");
    if (!mix || !scale || !nested) {
        emit(r, FAIL, "guest -> host call", "guest_host_function returned no address");
        return;
    }
    uint64_t got = run(R_CALL_HOST, mix, 5, 0);
    uint64_t want = host_mix(5, 3) + 5;
    check(r, "guest -> host call", got == want, "integer arguments: %llu (expected %llu)", (unsigned long long)got,
          (unsigned long long)want);

    got = run(R_CALL_HOST_FP, scale, double_bits(2.25), 3);
    want = double_bits(host_scale(2.25, 3));
    check(r, "guest -> host call (FP)", got == want, "xmm0 + rdi in, xmm0 out: %#llx (expected %#llx)",
          (unsigned long long)got, (unsigned long long)want);

    got = run(R_CALL_HOST, nested, 6, 0);
    want = 3 * 6 + 3 + 6;
    check(r, "host -> guest (nested)", got == want, "guest -> host -> guest -> host: %llu (expected %llu)",
          (unsigned long long)got, (unsigned long long)want);

    const uintptr_t sum10 = guest_host_function((const void *)host_sum10, "host_sum10");
    got = sum10 ? run(R_CALL_HOST_STACK, sum10, 0, 0) : 0;
    want = host_sum10(1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    check(r, "guest -> host (10 args)", sum10 && got == want, "6 reg + 4 stack args: %llu (expected %llu)",
          (unsigned long long)got, (unsigned long long)want);

    got = mixed_call();
    g_faulted = guest_cpu_take_fault(&g_fault);
    want = model_mixed();
    check(r, "host -> guest (stack, xmm)", got == want, "8 int + float + double, entry alignment: %#llx (expected %#llx)",
          (unsigned long long)got, (unsigned long long)want);
    const uintptr_t nested_mixed = guest_host_function((const void *)host_nested_mixed, "host_nested_mixed");
    got = nested_mixed ? run(R_CALL_HOST, nested_mixed, 0, 0) : 0;
    check(r, "nested guest call (stack, xmm)", nested_mixed && got == want,
          "guest -> host -> guest with stack and xmm arguments: %#llx (expected %#llx)", (unsigned long long)got,
          (unsigned long long)want);

    if (guest_cpu_backend() == GUEST_CPU_NATIVE) {
        emit(r, SKIP, "guest TLS (gs/fs base)", "native execution: host owns fs/gs");
        emit(r, SKIP, "clean early guest unwind", "native execution: uses thread longjmp");
    } else {
        uint64_t tcb[2] = {0x1122334455667788ull, 0x1020304050607080ull};
        guest_set_gs_base((uint64_t)(uintptr_t)tcb);
        got = run(R_TLS_READ, 0, 0, 0);
        guest_set_gs_base(0);
        want = tcb[0] + tcb[1];
        check(r, "guest TLS (gs/fs base)", got == want, "gs:[0] + fs:[8] = %#llx (expected %#llx)",
              (unsigned long long)got, (unsigned long long)want);

        const uintptr_t ret_now = guest_host_function((const void *)host_return_now, "host_return_now");
        got = ret_now ? run(R_RETURN_NOW, ret_now, 0x13572468ull, 0) : 0;
        check(r, "clean early guest unwind", ret_now && got == 0x13572468ull,
              "guest_cpu_return_now returned %#llx (expected 0x13572468)", (unsigned long long)got);
    }
}

/* Runs a routine that must stop with `want_trap` (at entry + `offset` when `in_routine`), then checks the thread
 * still runs guest code. */
static void expect_stop(Report *r, const char *name, int routine, uint32_t want_trap, int in_routine, size_t offset) {
    const uint64_t args[1] = {0};
    guest_call(g_entry[routine], args, 0);
    GuestFault fault;
    const int stopped = guest_cpu_take_fault(&fault);
    const uint64_t after = run(R_INTEGER, 3, 5, 0);
    const int recovered = !g_faulted && after == model_integer(3, 5);
    g_faulted = 0;
    if (!stopped) {
        emit(r, FAIL, name, "the guest call returned normally; expected stop %#x", want_trap);
        return;
    }
    const uint64_t want_rip = g_entry[routine] + offset;
    const int rip_ok = in_routine ? fault.rip == want_rip : fault.rip < g_entry[0] || fault.rip >= g_entry[0] + CODE_SIZE;
    check(r, name, fault.trap == want_trap && rip_ok && recovered,
          "stop %#x at %#llx (expected %#x %s); thread %s afterwards", fault.trap, (unsigned long long)fault.rip,
          want_trap, in_routine ? "in the routine" : "at the backend's return path",
          recovered ? "still runs guest code" : "is unusable");
}

/* mov eax, value; ret */
static void write_return_value(uint8_t *code, uint32_t value) {
    code[0] = 0xb8;
    memcpy(code + 1, &value, 4);
    code[5] = 0xc3;
}

/* Rewritten code runs only after an invalidation, and an invalidation must leave later translations possible: each
 * change below needs a new translation of the same address. */
static void test_code_change(Report *r) {
    uint8_t *code = code_alloc();
    if (!code) {
        emit(r, FAIL, "code change", "cannot allocate a code page");
        return;
    }
    static const uint32_t values[3] = {0x1111, 0x2222, 0x3333};
    uint64_t got[3] = {0, 0, 0};
    int ok = 1;
    for (int i = 0; i < 3 && ok; ++i) {
        if (i && code_unseal(code) != 0) { ok = 0; break; }
        write_return_value(code, values[i]);
        if (code_seal(code) != 0) { ok = 0; break; }
        if (i) guest_cpu_invalidate_code((uint64_t)(uintptr_t)code, CODE_SIZE);
        const uint64_t args[1] = {0};
        got[i] = guest_call((uintptr_t)code, args, 0) & 0xffffffffu;
        ok = !guest_cpu_take_fault(&g_fault) && got[i] == values[i];
    }
    code_free(code);
    check(r, "code change", ok, "rewritten and invalidated twice: %#llx %#llx %#llx (expected 0x1111 0x2222 0x3333)",
          (unsigned long long)got[0], (unsigned long long)got[1], (unsigned long long)got[2]);
}

enum { JOB_THREADS = 4, JOB_CALLS = 250 };
typedef struct {
    uintptr_t mix;
    uint64_t seed;
    int ok;
    int exit_twice;
} ThreadJob;

/* Each host thread gets its own guest state; calls on one must never see another's registers or traps. */
static void thread_job(ThreadJob *job) {
    job->ok = 1;
    for (uint64_t i = 0; i < JOB_CALLS && job->ok; ++i) {
        GuestFault fault;
        const uint64_t a = job->seed + i, b = i * 3 + 1;
        const uint64_t args[3] = {a, b, 0};
        const uint64_t got = guest_call(g_entry[R_INTEGER], args, 3);
        if (guest_cpu_take_fault(&fault) || got != model_integer(a, b)) job->ok = 0;
        const uint64_t host_args[2] = {job->mix, a};
        const uint64_t via_host = guest_call(g_entry[R_CALL_HOST], host_args, 2);
        if (guest_cpu_take_fault(&fault) || via_host != host_mix(a, 3) + a) job->ok = 0;
    }
    guest_cpu_thread_exit();
    if (job->exit_twice) guest_cpu_thread_exit();
}

#ifdef _WIN32
static DWORD WINAPI thread_entry(LPVOID job) {
    thread_job(job);
    return 0;
}
#else
static void *thread_entry(void *job) {
    thread_job(job);
    return NULL;
}
#endif

static void test_threads(Report *r) {
    const uintptr_t mix = guest_host_function((const void *)host_mix, "host_mix");
    ThreadJob jobs[JOB_THREADS];
    int started = 0, passed = 0;
    enum { STACK = 8 << 20 };
#ifdef _WIN32
    HANDLE threads[JOB_THREADS];
    for (int i = 0; i < JOB_THREADS; ++i) {
        jobs[i] = (ThreadJob){.mix = mix, .seed = (uint64_t)i << 32};
        threads[i] = CreateThread(NULL, STACK, thread_entry, &jobs[i], STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!threads[i]) break;
        started++;
    }
    for (int i = 0; i < started; ++i) {
        WaitForSingleObject(threads[i], INFINITE);
        CloseHandle(threads[i]);
    }
#else
    pthread_t threads[JOB_THREADS];
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, STACK);
    for (int i = 0; i < JOB_THREADS; ++i) {
        jobs[i] = (ThreadJob){.mix = mix, .seed = (uint64_t)i << 32};
        if (pthread_create(&threads[i], &attr, thread_entry, &jobs[i]) != 0) break;
        started++;
    }
    pthread_attr_destroy(&attr);
    for (int i = 0; i < started; ++i) pthread_join(threads[i], NULL);
#endif
    for (int i = 0; i < started; ++i) passed += jobs[i].ok;
    g_faulted = 0;
    check(r, "concurrent guest threads", mix && started == JOB_THREADS && passed == JOB_THREADS,
          "%d of %d threads x %d guest and guest -> host calls correct", passed, JOB_THREADS, JOB_CALLS);
}

enum { ENTRY_CALLS = 20000, LIFETIME_THREADS = 16 };

static int run_one_thread(ThreadJob *job) {
#ifdef _WIN32
    HANDLE thread = CreateThread(NULL, 8 << 20, thread_entry, job, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!thread) return 0;
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return 1;
#else
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8 << 20);
    const int started = pthread_create(&thread, &attr, thread_entry, job) == 0;
    pthread_attr_destroy(&attr);
    if (started) pthread_join(thread, NULL);
    return started;
#endif
}

/* Host entries, outermost and nested, leave the translator's call-return stack where they found it, and each thread's
 * guest state is created and released exactly once however often the thread exits. */
static void test_host_entries(Report *r) {
    if (guest_cpu_backend() != GUEST_CPU_FEX) {
        emit(r, SKIP, "balanced host entries", "native execution keeps no translated state");
        emit(r, SKIP, "guest state released per thread", "native execution keeps no translated state");
        return;
    }
    const uintptr_t nested = guest_host_function((const void *)host_nested, "host_nested");
    GuestCpuStats before, after;
    guest_cpu_stats(&before);
    int ok = nested != 0;
    for (uint64_t i = 0; i < ENTRY_CALLS && ok; ++i) {
        ok = run(R_INTEGER, i, i + 1, 0) == model_integer(i, i + 1) && !g_faulted;
        if (ok && i % 8 == 0) ok = run(R_CALL_HOST, nested, i, 0) == 3 * i + 3 + i && !g_faulted;
    }
    guest_cpu_stats(&after);
    check(r, "balanced host entries", ok && after.callret_unbalanced == before.callret_unbalanced &&
          after.callret_recentred == before.callret_recentred,
          "%d outermost entries, every 8th with a nested one: %llu unbalanced, %llu re-centred (expected 0, 0)",
          ENTRY_CALLS, (unsigned long long)(after.callret_unbalanced - before.callret_unbalanced),
          (unsigned long long)(after.callret_recentred - before.callret_recentred));

    const uintptr_t mix = guest_host_function((const void *)host_mix, "host_mix");
    guest_cpu_stats(&before);
    int ran = 0, passed = 0;
    for (int i = 0; i < LIFETIME_THREADS; ++i) {
        ThreadJob job = {.mix = mix, .seed = (uint64_t)i << 40, .exit_twice = i & 1};
        ran += run_one_thread(&job);
        passed += job.ok;
    }
    guest_cpu_stats(&after);
    const uint64_t created = after.contexts_created - before.contexts_created;
    const uint64_t destroyed = after.contexts_destroyed - before.contexts_destroyed;
    check(r, "guest state released per thread", mix && ran == LIFETIME_THREADS && passed == LIFETIME_THREADS &&
          created == LIFETIME_THREADS && destroyed == LIFETIME_THREADS,
          "%d threads one after another, half exiting twice: %llu created, %llu released (expected %d, %d)",
          LIFETIME_THREADS, (unsigned long long)created, (unsigned long long)destroyed, LIFETIME_THREADS,
          LIFETIME_THREADS);
}

static void test_termination(Report *r) {
    static const char *const names[] = {"controlled termination", "general protection fault", "unbalanced return"};
    if (!guest_cpu_feature(GUEST_FEATURE_CONTAINED_FAULTS)) {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
            emit(r, SKIP, names[i], "native execution: a guest trap would end the process");
        return;
    }
    expect_stop(r, names[0], R_HLT, GUEST_FAULT_STOPPED, 1, 5);
    expect_stop(r, names[1], R_CLI, 13, 1, 5);
    /* Returns to the backend's exit with its return address still on the stack: never a successful return. */
    expect_stop(r, names[2], R_UNBALANCED, GUEST_FAULT_UNBALANCED, 0, 0);

    const uint64_t zero[1] = {0};
    guest_call(g_entry[R_HLT], zero, 0);
    GuestFault f;
    GuestContext ctx;
    const int took = guest_cpu_take_fault_context(&f, &ctx);
    g_faulted = 0;
    check(r, "fault context capture", took && ctx.rip == f.rip && ctx.gpr[GUEST_RAX] == 1,
          "rip %#llx, rax %llu (expected %#llx, 1)", (unsigned long long)ctx.rip,
          (unsigned long long)ctx.gpr[GUEST_RAX], (unsigned long long)f.rip);
}

static uintptr_t g_halt_veneer;
static int g_host_frame_resumed;
static uint32_t g_ticks;

static uint64_t GUEST_HOST_ABI host_halt(uint64_t value) {
    guest_cpu_halt();
    return value;
}

static uint64_t GUEST_HOST_ABI host_nested_halt(uint64_t value) {
    const uint64_t args[2] = {g_halt_veneer, value};
    guest_call(g_entry[R_RETURN_NOW], args, 2);
    g_host_frame_resumed = 1;
    return value;
}

static uint64_t GUEST_HOST_ABI host_tick(uint64_t value) {
    __atomic_add_fetch(&g_ticks, 1, __ATOMIC_RELAXED);
#ifdef _WIN32
    Sleep(1);
#else
    const struct timespec delay = {0, 1000000};
    nanosleep(&delay, NULL);
#endif
    return value;
}

enum { HALT_LOOP_LIMIT = 5000 };
typedef struct {
    uintptr_t tick;
    uint64_t result;
    int faulted;
} LoopJob;

static void loop_job(LoopJob *job) {
    const uint64_t args[3] = {job->tick, 0, HALT_LOOP_LIMIT};
    GuestFault fault;
    job->result = guest_call(g_entry[R_HOST_LOOP], args, 3);
    job->faulted = guest_cpu_take_fault(&fault);
    guest_cpu_thread_exit();
}

#ifdef _WIN32
static DWORD WINAPI loop_entry(LPVOID job) {
    loop_job(job);
    return 0;
}
#else
static void *loop_entry(void *job) {
    loop_job(job);
    return NULL;
}
#endif

/* A halt raised on this thread must stop another one that keeps calling the host. */
static void test_halt_other_thread(Report *r) {
    LoopJob job = {guest_host_function((const void *)host_tick, "host_tick"), 1, 0};
    __atomic_store_n(&g_ticks, 0, __ATOMIC_RELAXED);
    int started = 0;
#ifdef _WIN32
    HANDLE thread = job.tick ? CreateThread(NULL, 0, loop_entry, &job, 0, NULL) : NULL;
    started = thread != NULL;
    for (int i = 0; started && i < 5000 && __atomic_load_n(&g_ticks, __ATOMIC_RELAXED) < 3; ++i) Sleep(1);
    guest_cpu_halt();
    if (started) {
        WaitForSingleObject(thread, 30000);
        CloseHandle(thread);
    }
#else
    pthread_t thread;
    started = job.tick && pthread_create(&thread, NULL, loop_entry, &job) == 0;
    const struct timespec delay = {0, 1000000};
    for (int i = 0; started && i < 5000 && __atomic_load_n(&g_ticks, __ATOMIC_RELAXED) < 3; ++i)
        nanosleep(&delay, NULL);
    guest_cpu_halt();
    if (started) pthread_join(thread, NULL);
#endif
    guest_cpu_halt_reset();
    const uint32_t ticks = __atomic_load_n(&g_ticks, __ATOMIC_RELAXED);
    g_faulted = 0;
    check(r, "halt stops other threads", started && !job.faulted && job.result == 0 && ticks >= 3 &&
                                             ticks < HALT_LOOP_LIMIT,
          "loop ended after %u host calls with result %llu (limit %d)", ticks, (unsigned long long)job.result,
          HALT_LOOP_LIMIT);
}

static void test_halt(Report *r) {
    guest_cpu_halt();
    const uint64_t refused = run(R_TRIPLE, 7, 0, 0);
    const int halted = guest_cpu_halted();
    guest_cpu_halt_reset();
    const uint64_t after = run(R_TRIPLE, 7, 0, 0);
    check(r, "halt refuses guest calls", halted && refused == 0 && after == 21, "halted: %llu, after reset: %llu",
          (unsigned long long)refused, (unsigned long long)after);

    static const char *const names[] = {"halt during a host call", "halt in a nested callback",
                                        "halt stops other threads"};
    if (guest_cpu_backend() != GUEST_CPU_FEX) {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
            emit(r, SKIP, names[i], "native execution: guest frames cannot be redirected");
        return;
    }
    g_halt_veneer = guest_host_function((const void *)host_halt, "host_halt");
    const uintptr_t nested = guest_host_function((const void *)host_nested_halt, "host_nested_halt");

    /* R_RETURN_NOW traps (ud2) if the guest ever resumes after the host call. */
    uint64_t got = run(R_RETURN_NOW, g_halt_veneer, 99, 0);
    guest_cpu_halt_reset();
    check(r, names[0], g_halt_veneer && got == 0, "guest left without consuming the result (%llu)",
          (unsigned long long)got);

    g_host_frame_resumed = 0;
    got = run(R_RETURN_NOW, nested, 5, 0);
    guest_cpu_halt_reset();
    check(r, names[1], nested && got == 0 && g_host_frame_resumed, "host frame %s, result %llu",
          g_host_frame_resumed ? "resumed and returned" : "was abandoned", (unsigned long long)got);

    test_halt_other_thread(r);
}

int guest_selftest_run(char *report, size_t report_size, GuestSelfTestSummary *summary) {
    GuestSelfTestSummary local = {0, 0, 0};
    if (!summary) summary = &local;
    *summary = local;
    Report r = {report, report_size, 0, summary};
    if (report && report_size) report[0] = 0;
    if (!report) r.size = 0;

    char error[256];
    if (guest_cpu_init(error, sizeof(error)) != 0) {
        if (report && report_size) snprintf(report, report_size, "Guest CPU backend %s unavailable: %s\n",
                                            guest_cpu_backend_name(), error);
        return -1;
    }
    uint8_t *code = code_alloc();
    if (!code) {
        if (report && report_size) snprintf(report, report_size, "Cannot allocate guest code memory\n");
        return -1;
    }
    memset(code, 0xcc, CODE_SIZE);
    for (int i = 0; i < R_COUNT; ++i) {
        memcpy(code + (size_t)i * SLOT, k_routines[i].bytes, k_routines[i].size);
        g_entry[i] = (uintptr_t)(code + (size_t)i * SLOT);
    }
    if (code_seal(code) != 0) {
        code_free(code);
        if (report && report_size) snprintf(report, report_size, "Cannot make guest code memory executable\n");
        return -1;
    }
    int n = snprintf(r.buf, r.size, "Guest CPU backend: %s\n", guest_cpu_backend_name());
    if (n > 0 && (size_t)n < r.size) r.used = (size_t)n;

    test_scalar(&r);
    test_float(&r);
    test_census(&r);
    test_calls(&r);
    test_code_change(&r);
    test_threads(&r);
    test_host_entries(&r);
    test_termination(&r);
    test_halt(&r);

    code_free(code);
    guest_cpu_thread_exit();
    if (r.used < r.size)
        snprintf(r.buf + r.used, r.size - r.used, "%u passed, %u failed, %u skipped\n", summary->passed,
                 summary->failed, summary->skipped);
    return (int)summary->failed;
}
