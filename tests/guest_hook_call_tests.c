/* SPDX-License-Identifier: GPL-2.0-or-later
 * GUEST_CALL and guest_hook_call_xmm: the plain call natively, and the arguments, count, float bits and return type a
 * translator adapter receives. */
#include "guest_hook.h"

#include <stdint.h>
#include <stdio.h>

static int failures;

#define EXPECT(cond, ...)                                                                                              \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            ++failures;                                                                                                \
            printf("FAIL  line %d: ", __LINE__);                                                                       \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static struct {
    uintptr_t function;
    uint64_t args[16], xmm[8];
    unsigned count, xmm_count, calls;
    uint64_t result;
} seen;

static uint64_t fake_call(uintptr_t function, const uint64_t *args, unsigned count) {
    seen.function = function;
    seen.count = count;
    seen.xmm_count = 0;
    for (unsigned i = 0; i < count && i < 16; ++i) seen.args[i] = args[i];
    ++seen.calls;
    return seen.result;
}

static uint64_t fake_call_xmm(uintptr_t function, const uint64_t *args, unsigned count, const uint64_t *xmm,
                              unsigned xmm_count) {
    fake_call(function, args, count);
    seen.xmm_count = xmm_count;
    for (unsigned i = 0; i < xmm_count && i < 8; ++i) seen.xmm[i] = xmm[i];
    return seen.result;
}

static int direct_calls;
static int GUEST_HOOK_ABI direct_three(uint64_t a, int b, const char *c) {
    ++direct_calls;
    return (int)a + b + (c ? c[0] : 0);
}
static uint8_t GUEST_HOOK_ABI direct_byte(uint64_t a) { return (uint8_t)(a + 1); }
static void GUEST_HOOK_ABI direct_eleven(uint64_t a0, const char *a1, int a2, int a3, const char *a4, const uint8_t *a5,
                                         int a6, int a7, int a8, int a9, const void *a10) {
    (void)a0, (void)a1, (void)a2, (void)a3, (void)a4, (void)a5, (void)a6, (void)a7, (void)a8, (void)a9, (void)a10;
    ++direct_calls;
}

static void native_path(void) {
    guest_hooks_set_guest_call(NULL);
    guest_hooks_set_guest_call_xmm(NULL);
    EXPECT(!guest_hook_translated(), "no adapter reads as native");
    seen.calls = 0;
    const int sum = GUEST_CALL(int, direct_three, 10, -3, "A");
    EXPECT(sum == 10 - 3 + 'A' && direct_calls == 1 && seen.calls == 0, "native GUEST_CALL calls directly: %d", sum);
    EXPECT(GUEST_CALL(uint8_t, direct_byte, 0x1ff) == 0x00, "native return type kept");
    GUEST_CALL(void, direct_eleven, 1, "r", 2, 3, "s", NULL, 1, 0xff, -1, 0, NULL);
    EXPECT(direct_calls == 2, "native eleven-argument call");
}

static void translated_path(void) {
    guest_hooks_set_guest_call(fake_call);
    EXPECT(guest_hook_translated(), "an adapter reads as translated");
    direct_calls = 0;
    seen.result = 0xffffffff00000007ull;
    const char *const text = "t";
    const int got = GUEST_CALL(int, direct_three, 5, -2, text);
    EXPECT(direct_calls == 0 && seen.calls == 1, "translated GUEST_CALL goes through the adapter");
    EXPECT(seen.function == (uintptr_t)direct_three, "function address passed");
    EXPECT(seen.count == 3, "argument count %u", seen.count);
    EXPECT(seen.args[0] == 5 && seen.args[1] == (uint64_t)(int64_t)-2 && seen.args[2] == (uint64_t)(uintptr_t)text,
           "integer, sign-extended int and pointer arguments");
    EXPECT(got == 7, "int return takes the low 32 bits: %d", got);
    seen.result = 0x1234;
    EXPECT(GUEST_CALL(uint8_t, direct_byte, 9) == 0x34, "uint8_t return takes al");

    GUEST_CALL(void, direct_eleven, 1, "r", 2, 3, "s", NULL, 1, 0xff, -1, 0, NULL);
    EXPECT(seen.count == 11 && seen.args[6] == 1 && seen.args[7] == 0xff && seen.args[8] == (uint64_t)(int64_t)-1 &&
               seen.args[9] == 0 && seen.args[10] == 0,
           "eleven arguments, five past the registers");

    guest_hooks_set_guest_call_xmm(fake_call_xmm);
    const uint64_t ints[2] = {0x40, 1};
    const uint64_t xmm[1] = {guest_hook_float_bits(0.5f)};
    guest_hook_call_xmm(0x1000, ints, 2, xmm, 1);
    EXPECT(seen.function == 0x1000 && seen.count == 2 && seen.xmm_count == 1 && seen.xmm[0] == 0x3f000000u,
           "float argument as its bit pattern in xmm0: %#llx", (unsigned long long)seen.xmm[0]);
    seen.calls = 0;
    guest_hook_call_xmm(0x2000, ints, 2, NULL, 0);
    EXPECT(seen.calls == 1 && seen.xmm_count == 0, "no float arguments");

    guest_hooks_set_guest_call(NULL);
    guest_hooks_set_guest_call_xmm(NULL);
}

int main(void) {
    native_path();
    translated_path();
    if (failures) return 1;
    puts("PASS  guest hook call adapter tests");
    return 0;
}
