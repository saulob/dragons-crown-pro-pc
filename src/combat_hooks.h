#ifndef DCP_COMBAT_HOOKS_H
#define DCP_COMBAT_HOOKS_H

#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

/* `frame` is the guest rbp of the game's ReceiveDamage, which still holds the attacker and the hit result. */
typedef void (*CombatHealthWrite)(uint64_t unit, int32_t after, uint64_t frame);

size_t combat_hook_stub_bytes(void);
/* 0 for a build that is not supported; otherwise 1, with `*site` 0 when the damage function is not found. */
int combat_hook_locate(const uint8_t *image, uint64_t size, const char *build, uint64_t *site);
int combat_hook_install(uint8_t *image, uint64_t size, uint64_t entry, const char *build, uint8_t *stubs,
                        size_t stubs_size);
void combat_hook_observe(CombatHealthWrite health_write);

#ifdef __cplusplus
}

#include <algorithm>
#include <array>

#include "appearance_hooks.h"

namespace dcp::combat {

// HP the write actually removes: overkill below 0 is not a loss, and a heal is none.
constexpr int64_t EffectiveLoss(int32_t before, int32_t after) {
    return std::max<int64_t>(0, int64_t(before) - std::max(after, 0));
}

inline constexpr uint64_t kAttackerOwnerFrame = 0x238;
inline constexpr uint64_t kAttackerUnitFrame = 0x208;
inline constexpr uint64_t kHitFlagsFrame = 0x17a;
inline constexpr uint16_t kCriticalHitFlag = 0x4;
inline constexpr uint32_t kOwnerKindOffset = 0x2980;

// The game's own kind ranges (its Category_Enemy_Normal and Category_Enemy_Boss tables), as stored in a unit's owner.
constexpr bool IsEnemyKind(int32_t kind) {
    return (kind >= 0xd && kind <= 0x2e) || (kind >= 0x31 && kind <= 0x47);
}
// Category_Object_Normal and Category_Object_BreakBox: traps, captives, barrels, boxes.
constexpr bool IsObjectKind(int32_t kind) {
    return (kind >= 0x4a && kind <= 0x6a) || (kind >= 0x6d && kind <= 0x72);
}

struct Fighter {
    enum class Status { kIgnored, kUnknown, kLocal, kRemote } status = Status::kIgnored;
    std::array<uint8_t, APPEARANCE_IDENTITY_BYTES> identity{};
    int klass = -1;
    int slot = -1;
};

enum class Discard {
    kNone, kNoAttacker, kAiAlly, kRemotePlayer, kEnemyAttacker, kObjectAttacker, kOtherAttacker, kNotEnemy, kUnknownFighter,
    kCount
};
const char* DiscardName(Discard discard);

struct HealthWrite {
    Fighter victim;
    int64_t taken = 0;
    Fighter attacker;
    int64_t dealt = 0;
    bool critical = false;
    bool defeated = false; // the hit took the enemy from alive to 0 HP, the game's own death test
    Discard discard = Discard::kNone;
};

bool RemoteParty(uint64_t seats);
bool SeatControlled(uint64_t seats, int slot);
int LocalSeats(uint64_t seats);
Fighter LocalFighter(uint64_t seats, uint64_t unit);
// The character of a party seat this PC controls, from the seat's own record.
Fighter SeatFighter(uint64_t seats, int slot);
// The character of a seat another client controls; kIgnored for a local or non-human unit.
Fighter RemoteFighter(uint64_t seats, uint64_t unit);
// The character another client's seat holds, whether or not a unit of it is at hand.
Fighter RemoteSeatFighter(uint64_t seats, int slot);
// LocalFighter for a unit or its owner (cheat hooks hold either); kUnknown when the pair does not check out.
Fighter BeneficiaryFighter(uint64_t seats, uint64_t unit_or_owner);
bool IsEnemyUnit(uint64_t unit);
// Why a hit by `unit` credits no local player.
Discard AttackerDiscard(uint64_t seats, uint64_t unit);
HealthWrite InspectHealthWrite(uint64_t seats, uint64_t unit, int32_t after, uint64_t frame);

} // namespace dcp::combat
#endif
#endif
