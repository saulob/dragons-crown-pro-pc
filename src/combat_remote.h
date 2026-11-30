/* A host's per-character combat totals for the guests it plays with (docs/ONLINE.md, Combat Statistics). Private room
 * internal attribute; the guest applies them to its own record before saving or publishing. */
#ifndef DCP_COMBAT_REMOTE_H
#define DCP_COMBAT_REMOTE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COMBAT_REMOTE_ATTR 0x7f05
#define COMBAT_REMOTE_FORMAT 1
#define COMBAT_REMOTE_MAX 4
#define COMBAT_REMOTE_METRICS 4 /* total damage, highest hit, enemies defeated, critical hits */
#define COMBAT_REMOTE_IDENTITY 18
#define COMBAT_REMOTE_ENTRY (1 + 1 + COMBAT_REMOTE_IDENTITY + COMBAT_REMOTE_METRICS * 4)
#define COMBAT_REMOTE_HEADER (1 + 8 + 1 + 1)
#define COMBAT_REMOTE_SIZE (COMBAT_REMOTE_HEADER + COMBAT_REMOTE_MAX * COMBAT_REMOTE_ENTRY)
#define COMBAT_REMOTE_LIMIT 1000000000u

typedef struct {
    uint8_t seat, klass;
    uint8_t identity[COMBAT_REMOTE_IDENTITY];
    uint32_t totals[COMBAT_REMOTE_METRICS];
} CombatRemoteCharacter;

typedef struct {
    uint8_t adventure[8];
    uint8_t round;
    int count;
    CombatRemoteCharacter characters[COMBAT_REMOTE_MAX];
} CombatRemoteSnapshot;

/* The 8-byte key of a 32-hex adventure id; 0 when the id is not one. */
int combat_remote_key(const char *adventure, uint8_t out[8]);
/* The attribute payload, or 0 for a snapshot that must not be sent. */
size_t combat_remote_encode(const CombatRemoteSnapshot *snapshot, uint8_t out[COMBAT_REMOTE_SIZE]);
/* 0 for a payload of another format, length or range. */
int combat_remote_decode(const uint8_t *data, size_t size, CombatRemoteSnapshot *snapshot);

/* The same character in two snapshots: same seat, class and identity. */
int combat_remote_same(const CombatRemoteCharacter *a, const CombatRemoteCharacter *b);
/* 1 when `next` holds no lower value than `last` for a character both carry. */
int combat_remote_grows(const CombatRemoteSnapshot *last, const CombatRemoteSnapshot *next);
/* 1 when both snapshots carry the same adventure, round, characters and totals. */
int combat_remote_equal(const CombatRemoteSnapshot *a, const CombatRemoteSnapshot *b);
/* Raises `totals` to `character`'s cumulative values; 1 when one grew. */
int combat_remote_merge(uint32_t totals[COMBAT_REMOTE_METRICS], const CombatRemoteCharacter *character);

#ifdef __cplusplus
}
#endif

#endif
