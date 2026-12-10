/* Hooks on the loaded game image: a few bytes at a verified site become a jump to a stub that saves the registers,
 * calls a host handler, restores them, runs the replaced instructions and returns to the next one. Nothing is written
 * to eboot.bin; the handler decides what the hook does, so an idle hook leaves the game running as it was. */
#ifndef DCP_GUEST_HOOK_H
#define DCP_GUEST_HOOK_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define GUEST_HOOK_ABI __attribute__((sysv_abi))
#else
#define GUEST_HOOK_ABI
#endif

/* The guest's registers at the hook, in memory order. A handler may change them: the stub loads them back. rbp and
 * the other callee-saved ones are here too, because the hooked code keeps its locals behind them. */
typedef struct {
    uint8_t xmm[8][16];
    uint64_t r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8, rdi, rsi, rdx, rcx, rax, rflags;
    uint64_t skip; /* set by a handler: return to the caller now, rax as left, where the return address is still on top;
                      at a replaced call, go on after it without making the call */
} GuestRegs;

typedef void (GUEST_HOOK_ABI *GuestHookHandler)(GuestRegs *regs);

#define GUEST_HOOK_MAX_LENGTH 16
#define GUEST_HOOK_MIN_LENGTH 5 /* a jmp rel32 */

typedef struct {
    const char *name;
    uint32_t offset;     /* image offset of the first replaced byte */
    uint8_t length;      /* whole instructions, GUEST_HOOK_MIN_LENGTH..GUEST_HOOK_MAX_LENGTH, no relative operands
                            except one call or jmp rel32 alone */
    uint8_t original[GUEST_HOOK_MAX_LENGTH];
    GuestHookHandler handler;
} GuestHook;

/* The image of the one supported game version. */
typedef struct {
    uint64_t size;
    uint64_t entry;
} GuestImageId;

typedef enum {
    GUEST_HOOK_OK = 0,
    GUEST_HOOK_WRONG_IMAGE,   /* size or entry is not the supported version's */
    GUEST_HOOK_BAD_HOOK,      /* length out of range, no handler */
    GUEST_HOOK_OUT_OF_RANGE,  /* a site outside the image */
    GUEST_HOOK_MISMATCH,      /* the bytes are not the original ones */
    GUEST_HOOK_OVERLAP,       /* two sites share bytes */
    GUEST_HOOK_NO_ROOM        /* the stub area is too small or too far from the image */
} GuestHookStatus;

const char *guest_hook_status_text(GuestHookStatus status);

/* Where a stub's `call` goes for a handler: the handler itself natively; a guest-callable veneer when guest code runs
 * under a translator (Android FEX: guest_host_function). 0 refuses the hook. NULL restores the native default. */
typedef uintptr_t (*GuestHookHandlerAddress)(const void *handler, const char *name);
void guest_hooks_set_handler_address(GuestHookHandlerAddress address);
/* The address guest code calls for a host function that a hand-written stub calls without the register save. */
uintptr_t guest_hook_handler_address(const void *handler, const char *name);

/* A handler calling a game function: a direct SysV call natively; under a translator the backend's entry into guest code
 * (Android FEX: guest_call and guest_call_xmm). Up to 16 integer arguments (past the sixth on the stack) and up to 8
 * float or double arguments as bit patterns in xmm0.. (a float in the low 32 bits). */
typedef uint64_t (*GuestHookCall)(uintptr_t function, const uint64_t *args, unsigned count);
typedef uint64_t (*GuestHookCallXmm)(uintptr_t function, const uint64_t *args, unsigned count, const uint64_t *xmm,
                                     unsigned xmm_count);
void guest_hooks_set_guest_call(GuestHookCall call);
void guest_hooks_set_guest_call_xmm(GuestHookCallXmm call);
/* 1 when game functions run under a translator: handlers must call them through guest_hook_call or GUEST_CALL. */
int guest_hook_translated(void);
uint64_t guest_hook_call(uintptr_t function, const uint64_t *args, unsigned count);
uint64_t guest_hook_call_xmm(uintptr_t function, const uint64_t *args, unsigned count, const uint64_t *xmm,
                             unsigned xmm_count);
/* The bit pattern of a float argument for guest_hook_call_xmm. */
static inline uint64_t guest_hook_float_bits(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/* GUEST_CALL(type, fn, args...): calls the game function `fn` (a typed function pointer) with integer or pointer
 * arguments only. Natively it is the plain call; under a translator the arguments go through guest_hook_call. */
#define GUEST_CALL_ARG(x) ((uint64_t)(uintptr_t)(x))
#define GUEST_CALL_N_(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, N, ...) N
#define GUEST_CALL_N(...) GUEST_CALL_N_(__VA_ARGS__, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define GUEST_CALL_MAP_1(a) GUEST_CALL_ARG(a)
#define GUEST_CALL_MAP_2(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_1(__VA_ARGS__)
#define GUEST_CALL_MAP_3(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_2(__VA_ARGS__)
#define GUEST_CALL_MAP_4(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_3(__VA_ARGS__)
#define GUEST_CALL_MAP_5(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_4(__VA_ARGS__)
#define GUEST_CALL_MAP_6(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_5(__VA_ARGS__)
#define GUEST_CALL_MAP_7(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_6(__VA_ARGS__)
#define GUEST_CALL_MAP_8(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_7(__VA_ARGS__)
#define GUEST_CALL_MAP_9(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_8(__VA_ARGS__)
#define GUEST_CALL_MAP_10(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_9(__VA_ARGS__)
#define GUEST_CALL_MAP_11(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_10(__VA_ARGS__)
#define GUEST_CALL_MAP_12(a, ...) GUEST_CALL_ARG(a), GUEST_CALL_MAP_11(__VA_ARGS__)
#define GUEST_CALL_CAT_(a, b) a##b
#define GUEST_CALL_CAT(a, b) GUEST_CALL_CAT_(a, b)
#define GUEST_CALL_MAP(...) GUEST_CALL_CAT(GUEST_CALL_MAP_, GUEST_CALL_N(__VA_ARGS__))(__VA_ARGS__)
#define GUEST_CALL(type, fn, ...)                                                                                   \
    (guest_hook_translated() ? (type)guest_hook_call((uintptr_t)(fn), (const uint64_t[]){GUEST_CALL_MAP(__VA_ARGS__)}, \
                                                     GUEST_CALL_N(__VA_ARGS__))                                         \
                             : (fn)(__VA_ARGS__))

/* Bytes of stub area one hook needs. */
size_t guest_hook_stub_size(void);

/* Checks the image against the supported version and every site, without writing. `bad` gets the index of the hook
 * that failed. */
GuestHookStatus guest_hooks_verify(const uint8_t *image, uint64_t size, uint64_t entry, const GuestImageId *id,
                                   const GuestHook *hooks, size_t count, size_t *bad);

/* Verifies, then writes the stubs into `stubs` (within 2 GiB of the image; executable once the caller protects it)
 * and the jumps into the image. Nothing is written when a check fails. */
GuestHookStatus guest_hooks_install(uint8_t *image, uint64_t size, uint64_t entry, const GuestImageId *id,
                                    const GuestHook *hooks, size_t count, uint8_t *stubs, size_t stubs_size,
                                    size_t *bad);

#ifdef __cplusplus
}

#include <type_traits>

/* A guest argument as SysV passes it: pointers as addresses, integers zero-extended from their own width (the callee
 * reads only that width, as from a 32-bit register). */
template <typename T>
inline uint64_t guest_hook_arg(T value) {
    if constexpr (std::is_pointer_v<T>) {
        return (uint64_t)(uintptr_t)value;
    } else {
        static_assert(std::is_integral_v<T> || std::is_enum_v<T>, "integer or pointer arguments only");
        return (uint64_t)(std::make_unsigned_t<std::conditional_t<std::is_enum_v<T>, uint64_t, T>>)value;
    }
}

/* Calls a game callback the host runtime holds (a void function of integer and pointer arguments): the plain call
 * natively; under a translator it is guest code and must be entered through guest_hook_call, never called directly. */
template <typename Fn, typename... Args>
inline void guest_hook_invoke(Fn fn, Args... args) {
    static_assert(sizeof...(Args) <= 16, "at most 16 integer arguments");
    if (!guest_hook_translated()) {
        fn(args...);
        return;
    }
    const uint64_t values[sizeof...(Args) + 1] = {guest_hook_arg(args)..., 0};
    guest_hook_call((uintptr_t)fn, values, (unsigned)sizeof...(Args));
}
#endif

#endif
