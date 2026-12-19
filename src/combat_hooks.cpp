#include "combat_hooks.h"

#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "dcp_cheats.h"
#include "dcp_party.h"

namespace {

// -1 is a byte that changes with the build's layout (a call displacement).
using Window = std::span<const int16_t>;

// The end of ReceiveDamage's HP update: the clamps and the store of the new HP into [r15+0xb0].
constexpr int16_t kStore[] = {0x39, 0xc3, 0x0f, 0x4e, 0xc3, 0x85, 0xdb, 0x41, 0x0f, 0x48, 0xc6, 0x41, 0x89, 0x87,
                              0xb0, 0x00, 0x00, 0x00, 0xc5, 0x7a, 0x2c, 0xb5, 0xf4, 0xfd, 0xff, 0xff};
constexpr uint64_t kStoreHook = 11;
constexpr uint8_t kStoreBytes = 7;

// The attacker's unit kept at [rbp-0x208].
constexpr int16_t kAttackerUnit[] = {0x4c, 0x89, 0xe7, 0xe8, -1,   -1,   -1,   -1,   0x48, 0x89, 0x85, 0xf8, 0xfd, 0xff,
                                     0xff, 0x48, 0x89, 0xdf, 0x48, 0x8b, 0x03, 0xff, 0x90, 0xd0, 0x00, 0x00, 0x00};
// The attacker's owner kept at [rbp-0x238] and the hit result the hit check fills at [rbp-0x190].
constexpr int16_t kHitCheck[] = {0x4c, 0x89, 0xa5, 0xc8, 0xfd, 0xff, 0xff, 0xe8, -1,   -1,   -1,   -1,   0x41, 0x89,
                                 0xc4, 0x48, 0x89, 0xdf, 0x4c, 0x89, 0xb5, 0xe0, 0xfd, 0xff, 0xff, 0x44, 0x88, 0xa5,
                                 0x89, 0xfe, 0xff, 0xff, 0x48, 0x89, 0xbd, 0x00, 0xfe, 0xff, 0xff};
// The hit flags word at [rbp-0x17a], whose bit 2 the game forwards as the critical flag of the damage number.
constexpr int16_t kCriticalFlag[] = {0x0f, 0xb7, 0x9d, 0x86, 0xfe, 0xff, 0xff, 0x41, 0xbc, 0xff, 0xff, 0xff, 0xff, 0x4d,
                                     0x85, 0xed, 0x74, 0x0c, 0x4c, 0x89, 0xef, 0xe8, -1,   -1,   -1,   -1,   0x44, 0x0f,
                                     0xbf, 0xe0};
struct Relation {
    Window window;
    int64_t from_store;
};
const Relation kRelations[] = {
    {kAttackerUnit, -0x6b0},
    {kHitCheck, -0x5e0},
    {kCriticalFlag, -0x2bc},
};

constexpr uint64_t kSearched = 0;
constexpr struct {
    std::string_view build;
    uint64_t store;
} kBuilds[] = {
    {"CUSA10454-1.00", 0xd8a78}, {"CUSA10454-1.01", 0xd8a78}, {"CUSA07001-1.00", 0xd8098},
    {"CUSA07001-1.02", 0xd8348}, {"CUSA07001-1.03", 0xd8398}, {"CUSA10209-1.00", 0xd8228},
    {"CUSA10209-1.02", kSearched}, {"CUSA10487-1.03", kSearched},
};

bool WindowAt(const uint8_t* image, uint64_t size, uint64_t at, Window window) {
    if (at > size || size - at < window.size()) return false;
    for (size_t i = 0; i < window.size(); ++i)
        if (window[i] >= 0 && image[at + i] != window[i]) return false;
    return true;
}

// The one place the window appears; 0 when it appears nowhere or more than once.
uint64_t FindOnce(const uint8_t* image, uint64_t size, Window window) {
    uint64_t found = 0;
    for (uint64_t at = 0; at + window.size() <= size; ++at) {
        if (image[at] != window[0] || !WindowAt(image, size, at, window)) continue;
        if (found) return 0;
        found = at;
    }
    return found;
}

CombatHealthWrite observe_write;

constexpr uint64_t kSeats = 0xa8;
constexpr uint64_t kSeatSize = 0x23b0;
constexpr uint64_t kSeatFlags = 0x21e4;

template <typename T>
T ReadGuest(uint64_t address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(uintptr_t(address)), sizeof(value));
    return value;
}

uint64_t Seat(uint64_t party, int slot) {
    return party + kSeats + uint64_t(slot) * kSeatSize;
}

uint64_t OwnedBy(uint64_t unit) {
    if (!unit) return 0;
    const auto owner = ReadGuest<uint64_t>(unit + dcp::cheats::kUnitOwnerOffset);
    return owner && ReadGuest<uint64_t>(owner + dcp::cheats::kOwnerUnitOffset) == unit ? owner : 0;
}

void GUEST_HOOK_ABI HealthWriteHook(GuestRegs* regs) {
    if (observe_write) observe_write(regs->r15, static_cast<int32_t>(regs->rax), regs->rbp);
}

int Unavailable(const char* build, const char* reason) {
    std::printf("Combat Statistics: unavailable for %s: %s\n", build ? build : "an unknown game build", reason);
    return 0;
}

} // namespace

namespace dcp::combat {

const char* DiscardName(Discard discard) {
    switch (discard) {
    case Discard::kNone: return "none";
    case Discard::kNoAttacker: return "no_attacker";
    case Discard::kAiAlly: return "ai_ally";
    case Discard::kRemotePlayer: return "remote_player";
    case Discard::kEnemyAttacker: return "enemy_attacker";
    case Discard::kObjectAttacker: return "object_attacker";
    case Discard::kOtherAttacker: return "other_attacker";
    case Discard::kNotEnemy: return "not_enemy";
    case Discard::kUnknownFighter: return "unknown_fighter";
    case Discard::kCount: break;
    }
    return "";
}

bool RemoteParty(uint64_t seats) {
    for (int i = 0; seats && i < party::kSlots; ++i)
        if (ReadGuest<int32_t>(Seat(seats, i) + APPEARANCE_SEAT_OWNER) == APPEARANCE_SEAT_REMOTE) return true;
    return false;
}

// The game's own controllable-seat test: owned by this client, flag bit 0 (not controlled) clear.
bool SeatControlled(uint64_t seats, int slot) {
    const uint64_t seat = Seat(seats, slot);
    return ReadGuest<int32_t>(seat + APPEARANCE_SEAT_OWNER) == APPEARANCE_SEAT_LOCAL && !(ReadGuest<uint32_t>(seat + kSeatFlags) & 1);
}

int LocalSeats(uint64_t seats) {
    int count = 0;
    for (int slot = 0; seats && slot < party::kSlots; ++slot) count += SeatControlled(seats, slot);
    return count;
}

// A unit of a human seat this client controls; AI allies and other clients' players are ignored.
Fighter LocalFighter(uint64_t seats, uint64_t unit) {
    const uint64_t owner = OwnedBy(unit);
    if (!seats || !owner || !(ReadGuest<uint32_t>(owner + cheats::kOwnerCategoryOffset) & cheats::kHumanPlayerCategory))
        return {};
    const auto slot = ReadGuest<int32_t>(unit + cheats::kUnitPlayerSlotOffset);
    const auto klass = ReadGuest<uint8_t>(unit + cheats::kUnitClassOffset);
    if (!party::ValidSlot(slot) || !party::ValidClass(klass)) return {Fighter::Status::kUnknown};
    if (!SeatControlled(seats, slot)) return {};
    const uint64_t seat = Seat(seats, slot);
    if (ReadGuest<uint8_t>(seat + APPEARANCE_RECORD_CLASS) != klass) return {Fighter::Status::kUnknown};
    return {Fighter::Status::kLocal, ReadGuest<std::array<uint8_t, APPEARANCE_IDENTITY_BYTES>>(seat + APPEARANCE_RECORD_IDENTITY),
            klass, slot};
}

Fighter SeatFighter(uint64_t seats, int slot) {
    if (!seats || !party::ValidSlot(slot) || !SeatControlled(seats, slot)) return {};
    const uint64_t seat = Seat(seats, slot);
    const auto klass = ReadGuest<uint8_t>(seat + APPEARANCE_RECORD_CLASS);
    if (!party::ValidClass(klass)) return {Fighter::Status::kUnknown};
    return {Fighter::Status::kLocal, ReadGuest<std::array<uint8_t, APPEARANCE_IDENTITY_BYTES>>(seat + APPEARANCE_RECORD_IDENTITY),
            klass, slot};
}

Fighter RemoteFighter(uint64_t seats, uint64_t unit) {
    const uint64_t owner = OwnedBy(unit);
    if (!seats || !owner || !(ReadGuest<uint32_t>(owner + cheats::kOwnerCategoryOffset) & cheats::kHumanPlayerCategory))
        return {};
    const auto slot = ReadGuest<int32_t>(unit + cheats::kUnitPlayerSlotOffset);
    const auto klass = ReadGuest<uint8_t>(unit + cheats::kUnitClassOffset);
    if (!party::ValidSlot(slot) || !party::ValidClass(klass)) return {Fighter::Status::kUnknown};
    const Fighter seat = RemoteSeatFighter(seats, slot);
    if (seat.status != Fighter::Status::kRemote)
        return seat.status == Fighter::Status::kIgnored ? Fighter{} : Fighter{Fighter::Status::kUnknown};
    if (seat.klass != klass) return {Fighter::Status::kUnknown};
    return seat;
}

Fighter RemoteSeatFighter(uint64_t seats, int slot) {
    if (!seats || !party::ValidSlot(slot)) return {};
    const uint64_t seat = Seat(seats, slot);
    if (ReadGuest<int32_t>(seat + APPEARANCE_SEAT_OWNER) != APPEARANCE_SEAT_REMOTE) return {};
    const auto klass = ReadGuest<uint8_t>(seat + APPEARANCE_RECORD_CLASS);
    if (!party::ValidClass(klass)) return {Fighter::Status::kUnknown};
    const auto identity = ReadGuest<std::array<uint8_t, APPEARANCE_IDENTITY_BYTES>>(seat + APPEARANCE_RECORD_IDENTITY);
    bool identified = false;
    for (const uint8_t b : identity) identified |= b != 0 && b != 0xcc;
    if (!identified) return {Fighter::Status::kUnknown};
    return {Fighter::Status::kRemote, identity, klass, slot};
}

Fighter BeneficiaryFighter(uint64_t seats, uint64_t unit_or_owner) {
    if (!unit_or_owner) return {Fighter::Status::kUnknown};
    uint64_t unit = unit_or_owner, owner = OwnedBy(unit);
    if (!owner) {
        unit = ReadGuest<uint64_t>(unit_or_owner + cheats::kOwnerUnitOffset);
        owner = unit ? OwnedBy(unit) : 0;
        if (owner != unit_or_owner) return {Fighter::Status::kUnknown};
    }
    if (seats) return LocalFighter(seats, unit);
    // Before the party is known, an enemy or an object is still not a player's character.
    return ReadGuest<uint32_t>(owner + cheats::kOwnerCategoryOffset) & cheats::kHumanPlayerCategory
               ? Fighter{Fighter::Status::kUnknown}
               : Fighter{};
}

bool IsEnemyUnit(uint64_t unit) {
    const uint64_t owner = OwnedBy(unit);
    return owner && !(ReadGuest<uint32_t>(owner + cheats::kOwnerCategoryOffset) & cheats::kHumanPlayerCategory) &&
           IsEnemyKind(ReadGuest<int32_t>(owner + kOwnerKindOffset));
}

Discard AttackerDiscard(uint64_t seats, uint64_t unit) {
    const uint64_t owner = OwnedBy(unit);
    if (!owner) return Discard::kNoAttacker;
    if (ReadGuest<uint32_t>(owner + cheats::kOwnerCategoryOffset) & cheats::kHumanPlayerCategory) {
        const auto slot = ReadGuest<int32_t>(unit + cheats::kUnitPlayerSlotOffset);
        if (!party::ValidSlot(slot)) return Discard::kUnknownFighter;
        if (ReadGuest<int32_t>(Seat(seats, slot) + APPEARANCE_SEAT_OWNER) == APPEARANCE_SEAT_REMOTE) return Discard::kRemotePlayer;
        return SeatControlled(seats, slot) ? Discard::kUnknownFighter : Discard::kAiAlly;
    }
    const auto kind = ReadGuest<int32_t>(owner + kOwnerKindOffset);
    if (IsEnemyKind(kind)) return Discard::kEnemyAttacker;
    return IsObjectKind(kind) ? Discard::kObjectAttacker : Discard::kOtherAttacker;
}

HealthWrite InspectHealthWrite(uint64_t seats, uint64_t unit, int32_t after, uint64_t frame) {
    HealthWrite write;
    if (!seats || !unit) return write;
    const int32_t before = ReadGuest<int32_t>(unit + cheats::kUnitHpOffset);
    const int64_t lost = EffectiveLoss(before, after);
    if (!lost) return write;
    write.victim = LocalFighter(seats, unit);
    if (write.victim.status == Fighter::Status::kLocal) {
        write.taken = lost;
        return write;
    }
    if (write.victim.status == Fighter::Status::kUnknown) {
        write.discard = Discard::kUnknownFighter;
        return write;
    }
    const uint64_t attacker_unit = frame ? ReadGuest<uint64_t>(frame - kAttackerUnitFrame) : 0;
    const uint64_t attacker_owner = frame ? ReadGuest<uint64_t>(frame - kAttackerOwnerFrame) : 0;
    if (!attacker_unit || !attacker_owner || OwnedBy(attacker_unit) != attacker_owner) {
        write.discard = Discard::kNoAttacker;
        return write;
    }
    write.attacker = LocalFighter(seats, attacker_unit);
    if (write.attacker.status == Fighter::Status::kIgnored) write.attacker = RemoteFighter(seats, attacker_unit);
    if (write.attacker.status != Fighter::Status::kLocal && write.attacker.status != Fighter::Status::kRemote) {
        write.discard = AttackerDiscard(seats, attacker_unit);
        return write;
    }
    if (!IsEnemyUnit(unit)) {
        write.discard = Discard::kNotEnemy;
        return write;
    }
    write.dealt = lost;
    write.critical = (ReadGuest<uint16_t>(frame - kHitFlagsFrame) & kCriticalHitFlag) != 0;
    write.defeated = before > 0 && after <= 0;
    return write;
}

} // namespace dcp::combat

extern "C" size_t combat_hook_stub_bytes() {
    return guest_hook_stub_size();
}

extern "C" int combat_hook_locate(const uint8_t* image, uint64_t size, const char* build, uint64_t* site) {
    *site = 0;
    for (const auto& known : kBuilds) {
        if (!build || known.build != build) continue;
        const uint64_t store = FindOnce(image, size, kStore);
        if (!store || (known.store != kSearched && store != known.store)) return 1;
        for (const Relation& relation : kRelations) {
            const uint64_t at = FindOnce(image, size, relation.window);
            if (!at || int64_t(at) - int64_t(store) != relation.from_store) return 1;
        }
        *site = store + kStoreHook;
        return 1;
    }
    return 0;
}

extern "C" int combat_hook_install(uint8_t* image, uint64_t size, uint64_t entry, const char* build, uint8_t* stubs,
                                   size_t stubs_size) {
    uint64_t site = 0;
    if (!combat_hook_locate(image, size, build, &site)) return Unavailable(build, "not a supported build");
    if (!site) return Unavailable(build, "the damage function was not found exactly once with its frame");
    GuestHook hook{"combat HP write", uint32_t(site), kStoreBytes, {}, HealthWriteHook};
    std::memcpy(hook.original, image + site, kStoreBytes);
    size_t bad = 0;
    const GuestHookStatus status = guest_hooks_install(image, size, entry, nullptr, &hook, 1, stubs, stubs_size, &bad);
    if (status != GUEST_HOOK_OK) return Unavailable(build, guest_hook_status_text(status));
    std::printf("Combat Statistics: on (%s), damage at 0x%llx\n", build, (unsigned long long)site);
    return 1;
}

extern "C" void combat_hook_observe(CombatHealthWrite health_write) {
    observe_write = health_write;
}
