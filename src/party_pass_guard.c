#include "party_pass_guard.h"

#include <stdio.h>
#include <string.h>

enum { SLOT_BASE = 0xa8, SAME_FUNCTION_REACH = 0x800, LOOKUP_REACH = 7 };
#define ANY (-1)

static const short kSeatLookup[] = {0x81, 0xfe, 0xff, 0x00, 0x00, 0x00, 0x75, 0x06, 0xb8, 0xff, 0xff, 0xff, 0xff, 0xc3};
static const short kLocalHuman[] = {0x48, 0x8b, 0x8f, 0xe0, 0x21, 0x00, 0x00, 0x85, 0xc9, 0x75, 0x11, 0x48, 0x8d, 0x15, ANY,
                                    ANY,  ANY,  ANY,  0x48, 0xc1, 0xe9, 0x20, 0xb0, 0x01, 0x85, 0x0a, 0x74, 0x02, 0x31, 0xc0, 0xc3};
static const short kFlagsTest[] = {0x48, 0x8d, 0x05, ANY, ANY, ANY, ANY, 0x8b, 0x00, 0x85, 0x87, 0xe4, 0x21, 0x00, 0x00};
enum { FLAGS_TEST_HOOK_AT = 7, FLAGS_TEST_LENGTH = 15 };

static void (*g_observer)(uint64_t count);
static uint64_t g_missing;

static unsigned char g_unseated[PARTY_PASS_GUARD_SLOT_FLAGS + sizeof(uint32_t)];

static uint64_t unseated_slot(void) {
    static const int32_t pad = 0xff, owner = -1;
    static const uint32_t flags = 0xffffffffu;
    memcpy(g_unseated + PARTY_PASS_GUARD_SLOT_PAD, &pad, sizeof(pad));
    memcpy(g_unseated + PARTY_PASS_GUARD_SLOT_OWNER, &owner, sizeof(owner));
    memcpy(g_unseated + PARTY_PASS_GUARD_SLOT_FLAGS, &flags, sizeof(flags));
    return (uint64_t)(uintptr_t)g_unseated;
}

static int shape_at(const unsigned char *image, uint64_t size, uint64_t at, const short *shape, size_t count) {
    if (at > size || size - at < count) return 0;
    for (size_t i = 0; i < count; ++i)
        if (shape[i] != ANY && image[at + i] != (unsigned char)shape[i]) return 0;
    return 1;
}
#define SHAPE(image, size, at, shape) shape_at(image, size, at, shape, sizeof(shape) / sizeof(*(shape)))

static int is_rex_w(unsigned char b) {
    return (b & 0xf8) == 0x48;
}

static int32_t rel32_at(const unsigned char *image, uint64_t at) {
    int32_t value;
    memcpy(&value, image + at, sizeof(value));
    return value;
}

static int moves_zero(const unsigned char *image, uint64_t size, uint64_t at, uint64_t *length) {
    static const unsigned char zero[4] = {0};
    const uint64_t prefix = image[at] == 0x41;
    if (at + prefix + 5 > size || (image[at + prefix] & 0xf8) != 0xb8 || memcmp(image + at + prefix + 1, zero, 4)) return 0;
    *length = prefix + 5;
    return 1;
}

/* The slot the pass makes from the lookup's answer ends at the cmovbe that leaves 0 past the fourth: the lookup, the
 * slot address from its index, then the test of that slot. */
static int lookup_before(const unsigned char *image, uint64_t size, uint64_t imul) {
    for (uint64_t gap = 0; gap <= LOOKUP_REACH; ++gap) {
        if (imul < gap + 7 || image[imul - gap - 2] != 0x48 || image[imul - gap - 1] != 0x98) continue;
        const uint64_t call = imul - gap - 7;
        if (image[call] == 0xe9) return 1;
        if (image[call] != 0xe8) continue;
        const int64_t target = (int64_t)call + 5 + rel32_at(image, call + 1);
        return target >= 0 && SHAPE(image, size, (uint64_t)target, kSeatLookup);
    }
    return 0;
}

static int site_at(const unsigned char *image, uint64_t size, uint64_t imul, PartyPassGuardForm *form, uint64_t *site) {
    static const short kImul[] = {0x48, 0x69, 0xc8, 0xb0, 0x23, 0x00, 0x00, 0x83, 0xf8, 0x03};
    if (!SHAPE(image, size, imul, kImul) || !lookup_before(image, size, imul)) return 0;
    uint64_t at = imul + 10;
    if (at + 8 > size || (image[at] != 0x48 && image[at] != 0x49) || image[at + 1] != 0x8d || image[at + 2] != 0x84 ||
        (image[at + 3] & 0xf8) != 0x08 || rel32_at(image, at + 4) != SLOT_BASE)
        return 0;
    at += 8;
    uint64_t length;
    if (moves_zero(image, size, at, &length)) at += length;
    if (at + 4 > size || !is_rex_w(image[at]) || image[at + 1] != 0x0f || image[at + 2] != 0x46 ||
        (image[at + 3] >> 6) != 3 || (image[at + 3] & 7) != 0 || (image[at] & 1))
        return 0;
    const unsigned dest = ((image[at] & 4) ? 8u : 0u) | ((image[at + 3] >> 3) & 7u);
    at += 4;
    if (at + 8 <= size && image[at] == (0x48 | (dest >= 8 ? 4 : 0)) && image[at + 1] == 0x89 &&
        image[at + 2] == (0xc0 | ((dest & 7) << 3) | 7) && image[at + 3] == 0xe8) {
        const int64_t target = (int64_t)at + 8 + rel32_at(image, at + 4);
        if (target < 0 || !SHAPE(image, size, (uint64_t)target, kLocalHuman)) return 0;
        *form = PARTY_PASS_GUARD_SEAT_TEST;
        *site = at + 3;
        return 1;
    }
    if (dest == 7 && SHAPE(image, size, at, kFlagsTest) && at + FLAGS_TEST_LENGTH + 2 <= size &&
        (image[at + FLAGS_TEST_LENGTH] == 0x75 || (image[at + FLAGS_TEST_LENGTH] == 0x0f && image[at + FLAGS_TEST_LENGTH + 1] == 0x85))) {
        *form = PARTY_PASS_GUARD_FLAGS_TEST;
        *site = at + FLAGS_TEST_HOOK_AT;
        return 1;
    }
    return 0;
}

const char *party_pass_guard_locate(const unsigned char *image, uint64_t size, PartyPassGuardSites *sites) {
    memset(sites, 0, sizeof(*sites));
    uint64_t found[PARTY_PASS_GUARD_SITES + 1] = {0};
    int count = 0, forms[2] = {0};
    for (uint64_t at = 0; at + 10 <= size; ++at) {
        if (image[at] != 0x48 || image[at + 1] != 0x69) continue;
        PartyPassGuardForm form;
        uint64_t site;
        if (!site_at(image, size, at, &form, &site)) continue;
        ++forms[form - 1];
        if (count < PARTY_PASS_GUARD_SITES) found[count] = site;
        sites->form = form;
        ++count;
    }
    if (!count) return "no party pass slot test found";
    if (forms[0] && forms[1]) return "party pass slot tests of both forms";
    if (count != PARTY_PASS_GUARD_SITES) return "party pass slot tests are not exactly two";
    if (found[1] - found[0] > SAME_FUNCTION_REACH) return "party pass slot tests are not in one function";
    memcpy(sites->sites, found, sizeof(sites->sites));
    return NULL;
}

size_t party_pass_guard_stub_bytes(void) {
    return PARTY_PASS_GUARD_SITES * guest_hook_stub_size();
}

void party_pass_guard_set_observer(void (*observer)(uint64_t count)) {
    g_observer = observer;
}

static void note_missing_seat(void) {
    const uint64_t count = ++g_missing;
    if (g_observer) g_observer(count);
    if (!(count & (count - 1))) printf("Online party pass: a local player has no seat; skipped safely (%llu)\n", (unsigned long long)count);
}

void GUEST_HOOK_ABI party_pass_guard_seat_test(GuestRegs *regs) {
    if (regs->rdi) return;
    regs->rax = 0;
    regs->skip = 1;
    note_missing_seat();
}

void GUEST_HOOK_ABI party_pass_guard_flags_test(GuestRegs *regs) {
    if (regs->rdi) return;
    regs->rdi = unseated_slot();
    note_missing_seat();
}

static int unavailable(const char *game, const char *reason) {
    printf("Party pass guard: unavailable for %s: %s\n", game ? game : "an unknown game build", reason);
    return 0;
}

int party_pass_guard_install(unsigned char *image, uint64_t size, uint64_t entry, const char *game, unsigned char *stubs,
                             size_t stubs_size) {
    if (!game) return unavailable(game, "not a supported build");
    PartyPassGuardSites sites;
    const char *why = party_pass_guard_locate(image, size, &sites);
    if (why) return unavailable(game, why);
    const int seat_test = sites.form == PARTY_PASS_GUARD_SEAT_TEST;
    GuestHook hooks[PARTY_PASS_GUARD_SITES];
    for (int i = 0; i < PARTY_PASS_GUARD_SITES; ++i) {
        const uint8_t length = seat_test ? 5 : PARTY_PASS_GUARD_FLAGS_SITE_BYTES;
        hooks[i] = (GuestHook){seat_test ? "party pass local human test" : "party pass flags test", (uint32_t)sites.sites[i], length,
                               {0}, seat_test ? party_pass_guard_seat_test : party_pass_guard_flags_test};
        memcpy(hooks[i].original, image + sites.sites[i], length);
    }
    size_t bad = 0;
    const GuestHookStatus status = guest_hooks_install(image, size, entry, NULL, hooks, PARTY_PASS_GUARD_SITES, stubs, stubs_size, &bad);
    if (status != GUEST_HOOK_OK) return unavailable(game, guest_hook_status_text(status));
    printf("Party pass guard: on (%s)\n", game);
    return 1;
}
