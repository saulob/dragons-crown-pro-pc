/* Online party pass guard: the scene's party pass reads the party slot of every signed-in local player and tests whether
 * it is a local human. The game's lookup answers "no seat" for a local player that has none, and the pass then tests a null
 * slot. The guard answers that test as the game does for a slot that is not a local human, so the pass goes on to the next
 * player; a seat that exists is tested as before. */
#ifndef DCP_PARTY_PASS_GUARD_H
#define DCP_PARTY_PASS_GUARD_H

#include <stddef.h>
#include <stdint.h>

#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PARTY_PASS_GUARD_SEAT_TEST = 1,  /* the slot goes to the game's "is a local human" function */
    PARTY_PASS_GUARD_FLAGS_TEST = 2, /* the slot's flags are tested inline */
} PartyPassGuardForm;

enum {
    PARTY_PASS_GUARD_SITES = 2,
    PARTY_PASS_GUARD_FLAGS_SITE_BYTES = 8,
    PARTY_PASS_GUARD_SLOT_FLAGS = 0x21e4,
    PARTY_PASS_GUARD_SLOT_OWNER = 0x21e0,
    PARTY_PASS_GUARD_SLOT_PAD = 0x21dc,
};

typedef struct {
    PartyPassGuardForm form;
    uint64_t sites[PARTY_PASS_GUARD_SITES];
} PartyPassGuardSites;

/* Finds the two tests of a looked-up slot by their code, whatever hooks sit on the lookups before them. NULL when found,
 * else why not: no site, the sites of both forms, or a number of sites other than two. */
const char *party_pass_guard_locate(const unsigned char *image, uint64_t size, PartyPassGuardSites *sites);

size_t party_pass_guard_stub_bytes(void);

/* Hooks the two tests; 1 when installed. Writes nothing and says why when the code or the stub space does not fit. */
int party_pass_guard_install(unsigned char *image, uint64_t size, uint64_t entry, const char *game, unsigned char *stubs,
                             size_t stubs_size);

/* Told how many times the guard has answered for a missing seat, each time it does. */
void party_pass_guard_set_observer(void (*observer)(uint64_t count));

/* From guest code at the call of the local-human function (rdi the slot). */
void GUEST_HOOK_ABI party_pass_guard_seat_test(GuestRegs *regs);

/* From guest code at the inline flags test (rdi the slot). */
void GUEST_HOOK_ABI party_pass_guard_flags_test(GuestRegs *regs);

#ifdef __cplusplus
}
#endif

#endif
