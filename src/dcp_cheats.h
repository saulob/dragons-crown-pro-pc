// The cheats: one list for the launcher page, the in-game menu and the saved settings, the session layer the menu
// changes, and the rules the game hooks apply. Logic only: no game memory, no window.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

namespace dcp::cheats {

enum class Cheat : uint8_t {
    InfiniteHealth,
    InfiniteAllyHealth,
    InfiniteMana,
    InfiniteAllyMana,
    InfiniteLives,
    InfiniteDurability,
    InfiniteAllyDurability,
    InfiniteArrows,
    InfiniteSkillPoints,
    InfiniteSkillUses,
    InfiniteItems,
    InfiniteAllySkillUses,
    InfiniteAllyItems,
    InfiniteGold
};
inline constexpr size_t kCheatCount = 14;
inline constexpr bool kCheatDefault = false;

inline constexpr char kInfiniteHealthKey[] = "cheat_infinite_health";
inline constexpr char kInfiniteAllyHealthKey[] = "cheat_infinite_ally_health";
inline constexpr char kInfiniteManaKey[] = "cheat_infinite_mana";
inline constexpr char kInfiniteAllyManaKey[] = "cheat_infinite_ally_mana";
inline constexpr char kInfiniteLivesKey[] = "cheat_infinite_lives";
inline constexpr char kInfiniteDurabilityKey[] = "cheat_infinite_durability";
inline constexpr char kInfiniteAllyDurabilityKey[] = "cheat_infinite_ally_durability";
inline constexpr char kInfiniteArrowsKey[] = "cheat_infinite_arrows";
inline constexpr char kInfiniteSkillPointsKey[] = "cheat_infinite_skill_points";
inline constexpr char kInfiniteSkillUsesKey[] = "cheat_infinite_skill_uses";
inline constexpr char kInfiniteItemsKey[] = "cheat_infinite_items";
inline constexpr char kInfiniteAllySkillUsesKey[] = "cheat_infinite_ally_skill_uses";
inline constexpr char kInfiniteAllyItemsKey[] = "cheat_infinite_ally_items";
inline constexpr char kInfiniteGoldKey[] = "cheat_infinite_gold";
inline constexpr char kLegacyMovementSpeedKey[] = "cheat_movement_speed_2x";

struct CheatInfo {
    Cheat cheat;
    const char* key;
    const char* label;
    const char* description;
};

inline constexpr CheatInfo kCheats[] = {
    {Cheat::InfiniteHealth, kInfiniteHealthKey, "Infinite Health", "Freezes local human players' current health"},
    {Cheat::InfiniteAllyHealth, kInfiniteAllyHealthKey, "Infinite Ally Health",
     "Freezes AI allies' current health"},
    {Cheat::InfiniteMana, kInfiniteManaKey, "Infinite Mana", "Prevent mana from decreasing when casting spells"},
    {Cheat::InfiniteAllyMana, kInfiniteAllyManaKey, "Infinite Ally Mana",
     "Prevent AI allies' mana from decreasing when casting spells"},
    {Cheat::InfiniteLives, kInfiniteLivesKey, "Infinite Lives", "Prevent remaining lives from decreasing"},
    {Cheat::InfiniteDurability, kInfiniteDurabilityKey, "Infinite Durability",
     "Prevent equipped gear from losing durability"},
    {Cheat::InfiniteAllyDurability, kInfiniteAllyDurabilityKey, "Infinite Ally Durability",
     "Prevent AI allies' equipped gear from losing durability"},
    {Cheat::InfiniteArrows, kInfiniteArrowsKey, "Infinite Arrows", "Prevent the Elf's arrows from decreasing"},
    {Cheat::InfiniteSkillPoints, kInfiniteSkillPointsKey, "Infinite Skill Points",
     "Prevent skill points from decreasing when spent"},
    {Cheat::InfiniteSkillUses, kInfiniteSkillUsesKey, "Infinite Skill Uses",
     "Prevent equipped skill uses from decreasing when used"},
    {Cheat::InfiniteItems, kInfiniteItemsKey, "Infinite Items", "Prevent consumable items from decreasing when used"},
    {Cheat::InfiniteAllySkillUses, kInfiniteAllySkillUsesKey, "Infinite Ally Skill Uses",
     "Prevent AI allies' equipped skill uses from decreasing when used"},
    {Cheat::InfiniteAllyItems, kInfiniteAllyItemsKey, "Infinite Ally Items",
     "Prevent AI allies' consumable items from decreasing when used"},
    {Cheat::InfiniteGold, kInfiniteGoldKey, "Infinite Gold", "Prevent gold from decreasing when spent"},
};
static_assert(std::size(kCheats) == kCheatCount);

inline constexpr char kLauncherPageSubtitle[] = "Optional gameplay modifiers";
inline constexpr char kLauncherHelp[] =
    "Press F10 while playing to open the Cheats menu. Changes made there apply only to the current session. Meant for "
    "offline and local play.";
inline constexpr char kOnlineLockoutText[] = "Cheats are disabled while Online Play is enabled";

constexpr size_t Index(Cheat cheat) {
    return static_cast<size_t>(cheat);
}

// One-shot commands of the in-game menu. They are not cheats: nothing is saved or kept On.
enum class Action : uint8_t { AddSkillPoints, AddGold, AddLevel, FillHealth, SetLowHealth, FillAllyHealth, SetAllyLowHealth };
inline constexpr size_t kActionCount = 7;

struct ActionInfo {
    Action action;
    Cheat after; // the menu lists the action right below this cheat
    const char* label;
    const char* verb;
};

inline constexpr ActionInfo kActions[] = {
    {Action::AddSkillPoints, Cheat::InfiniteSkillPoints, "Add 100 Skill Points", "Add"},
    {Action::AddGold, Cheat::InfiniteGold, "Add 1,000 Gold", "Add"},
    {Action::AddLevel, Cheat::InfiniteGold, "Level Up (+1 Level)", "Add"},
    {Action::FillHealth, Cheat::InfiniteAllyHealth, "Fill Health", nullptr},
    {Action::FillAllyHealth, Cheat::InfiniteAllyHealth, "Fill Ally Health", nullptr},
    {Action::SetLowHealth, Cheat::InfiniteAllyHealth, "Set Low Health", nullptr},
    {Action::SetAllyLowHealth, Cheat::InfiniteAllyHealth, "Set Ally Low Health", nullptr},
};
static_assert(std::size(kActions) == kActionCount);

constexpr size_t Index(Action action) {
    return static_cast<size_t>(action);
}

// What the in-game menu changed. It only records differences from the saved value, so the saved value is never
// altered and a cheat toggled back follows the saved value again.
class SessionCheats {
public:
    bool Effective(Cheat cheat, bool saved) const {
        const uint8_t state = states_[Index(cheat)].load(std::memory_order_relaxed);
        return state == kFollowsSaved ? saved : state == kOn;
    }

    void Set(Cheat cheat, bool saved, bool enabled) {
        states_[Index(cheat)].store(enabled == saved ? kFollowsSaved : (enabled ? kOn : kOff),
                                    std::memory_order_relaxed);
    }

    // Returns the new state.
    bool Toggle(Cheat cheat, bool saved) {
        const bool enabled = !Effective(cheat, saved);
        Set(cheat, saved, enabled);
        return enabled;
    }

    void Reset() {
        for (std::atomic<uint8_t>& state : states_) {
            state.store(kFollowsSaved, std::memory_order_relaxed);
        }
    }

private:
    static constexpr uint8_t kFollowsSaved = 0;
    static constexpr uint8_t kOff = 1;
    static constexpr uint8_t kOn = 2;

    std::array<std::atomic<uint8_t>, kCheatCount> states_{};
};

// A multi-value setting, not a cheat: the saved text is the value itself; Off is 1, or 100 for a percentage.
struct Choice {
    int value;
    const char* saved;
    const char* label;
};

inline constexpr char kExperienceMultiplierKey[] = "cheat_experience_multiplier";
inline constexpr char kExperienceMultiplierName[] = "Experience Multiplier";
inline constexpr char kExperienceMultiplierHelp[] = "Multiplies the experience each award adds";

inline constexpr Choice kExperienceChoices[] = {
    {1, "1", "Off"}, {2, "2", "2x"}, {5, "5", "5x"}, {10, "10", "10x"}, {100, "100", "100x"},
};
inline constexpr int kExperienceMultiplierOff = 1;

inline constexpr char kDamageMultiplierKey[] = "cheat_damage_multiplier";
inline constexpr char kDamageMultiplierName[] = "Damage Multiplier";
inline constexpr char kDamageMultiplierHelp[] = "Multiplies the damage enemies take";

inline constexpr Choice kDamageMultiplierChoices[] = {
    {1, "1", "Off"}, {2, "2", "2x"}, {5, "5", "5x"}, {10, "10", "10x"}, {100, "100", "100x"},
};
inline constexpr int kDamageMultiplierOff = 1;

inline constexpr char kMovementSpeedKey[] = "cheat_movement_speed";
inline constexpr char kMovementSpeedName[] = "Movement Speed";
inline constexpr char kMovementSpeedHelp[] = "Multiplies the normal movement speed";

inline constexpr Choice kMovementSpeedChoices[] = {
    {1, "1", "Off"}, {2, "2", "2x"}, {4, "4", "4x"},
};
inline constexpr int kMovementSpeedOff = 1;

inline constexpr char kDamageTakenKey[] = "cheat_damage_taken";
inline constexpr char kDamageTakenName[] = "Damage Taken";
inline constexpr char kDamageTakenHelp[] = "Scales the damage local human players take";

inline constexpr Choice kDamageTakenChoices[] = {
    {100, "100", "100%"}, {75, "75", "75%"}, {50, "50", "50%"}, {25, "25", "25%"}, {0, "0", "0%"},
};
inline constexpr int kDamageTakenOff = 100;

constexpr bool IsListedChoice(std::span<const Choice> choices, int value) {
    for (const Choice& choice : choices) {
        if (choice.value == value) {
            return true;
        }
    }
    return false;
}

constexpr int ListedChoice(std::span<const Choice> choices, int value, int fallback) {
    return IsListedChoice(choices, value) ? value : fallback;
}

// A saved text as a value; anything that is not listed is the fallback.
constexpr int ChoiceFromSaved(std::span<const Choice> choices, std::string_view saved, int fallback) {
    for (const Choice& choice : choices) {
        if (saved == choice.saved) {
            return choice.value;
        }
    }
    return fallback;
}

constexpr const char* ChoiceLabel(std::span<const Choice> choices, int value) {
    for (const Choice& choice : choices) {
        if (choice.value == value) {
            return choice.label;
        }
    }
    return choices[0].label;
}

// The next value in list order; after the last one it is the first again.
constexpr int NextChoice(std::span<const Choice> choices, int value) {
    size_t index = 0;
    for (size_t i = 0; i < choices.size(); ++i) {
        if (choices[i].value == value) {
            index = i;
        }
    }
    return choices[(index + 1) % choices.size()].value;
}

constexpr int ListedExperienceMultiplier(int multiplier) {
    return ListedChoice(kExperienceChoices, multiplier, kExperienceMultiplierOff);
}

constexpr int ExperienceMultiplierFromSaved(std::string_view saved) {
    return ChoiceFromSaved(kExperienceChoices, saved, kExperienceMultiplierOff);
}

constexpr const char* ExperienceMultiplierLabel(int multiplier) {
    return ChoiceLabel(kExperienceChoices, multiplier);
}

constexpr int NextExperienceMultiplier(int multiplier) {
    return NextChoice(kExperienceChoices, multiplier);
}

constexpr int ListedDamageTaken(int percent) {
    return ListedChoice(kDamageTakenChoices, percent, kDamageTakenOff);
}

constexpr int DamageTakenFromSaved(std::string_view saved) {
    return ChoiceFromSaved(kDamageTakenChoices, saved, kDamageTakenOff);
}

constexpr const char* DamageTakenLabel(int percent) {
    return ChoiceLabel(kDamageTakenChoices, percent);
}

constexpr int NextDamageTaken(int percent) {
    return NextChoice(kDamageTakenChoices, percent);
}

constexpr int ListedDamageMultiplier(int multiplier) {
    return ListedChoice(kDamageMultiplierChoices, multiplier, kDamageMultiplierOff);
}

constexpr int DamageMultiplierFromSaved(std::string_view saved) {
    return ChoiceFromSaved(kDamageMultiplierChoices, saved, kDamageMultiplierOff);
}

constexpr const char* DamageMultiplierLabel(int multiplier) {
    return ChoiceLabel(kDamageMultiplierChoices, multiplier);
}

constexpr int NextDamageMultiplier(int multiplier) {
    return NextChoice(kDamageMultiplierChoices, multiplier);
}

constexpr int ListedMovementSpeed(int multiplier) {
    return ListedChoice(kMovementSpeedChoices, multiplier, kMovementSpeedOff);
}

constexpr int MovementSpeedFromSaved(std::string_view saved) {
    return ChoiceFromSaved(kMovementSpeedChoices, saved, kMovementSpeedOff);
}

// The old Movement Speed 2x setting was a boolean; On means 2x.
constexpr int MovementSpeedFromLegacy(std::string_view saved) {
    return saved == "1" || saved == "true" || saved == "on" ? 2 : kMovementSpeedOff;
}

constexpr const char* MovementSpeedLabel(int multiplier) {
    return ChoiceLabel(kMovementSpeedChoices, multiplier);
}

constexpr int NextMovementSpeed(int multiplier) {
    return NextChoice(kMovementSpeedChoices, multiplier);
}

// The experience an award adds, multiplied once. Only a positive award is multiplied; the result stops at the int32
// maximum, which keeps the sum with the character's total (a 32-bit field, clamped to the cap after) from wrapping.
constexpr int64_t MultipliedExperience(int multiplier, int64_t awarded) {
    if (multiplier <= kExperienceMultiplierOff || awarded <= 0) {
        return awarded;
    }
    if (awarded > INT32_MAX / multiplier) {
        return INT32_MAX;
    }
    return awarded * multiplier;
}

// The menu's value for this session. Like SessionCheats, a change is kept as a difference from the saved value, so
// cycling back to the saved value follows the launcher again.
class SessionChoice {
public:
    int Effective(int saved) const {
        const int changed = changed_.load(std::memory_order_relaxed);
        return changed == kFollowsSaved ? saved : changed;
    }

    void Reset() { changed_.store(kFollowsSaved, std::memory_order_relaxed); }

protected:
    // Returns the new value.
    int Cycle(std::span<const Choice> choices, int saved) {
        const int next = NextChoice(choices, Effective(saved));
        changed_.store(next == saved ? kFollowsSaved : next, std::memory_order_relaxed);
        return next;
    }

private:
    static constexpr int kFollowsSaved = -1; // 0 is a value: Damage Taken 0%
    std::atomic<int> changed_{kFollowsSaved};
};

class SessionExperience : public SessionChoice {
public:
    int Cycle(int saved) { return SessionChoice::Cycle(kExperienceChoices, saved); }
};

class SessionDamageTaken : public SessionChoice {
public:
    int Cycle(int saved) { return SessionChoice::Cycle(kDamageTakenChoices, saved); }
};

class SessionDamageMultiplier : public SessionChoice {
public:
    int Cycle(int saved) { return SessionChoice::Cycle(kDamageMultiplierChoices, saved); }
};

class SessionMovementSpeed : public SessionChoice {
public:
    int Cycle(int saved) { return SessionChoice::Cycle(kMovementSpeedChoices, saved); }
};

// The game's unit (the object that holds HP and MP) and its owner, as laid out in v1.03. A unit's slot is the player
// index the CREATE_PLAYER handler stores (0..3); the owner's category word has the human-player bit for players only.
inline constexpr uint32_t kUnitOwnerOffset = 0x1e0;
inline constexpr uint32_t kUnitPlayerSlotOffset = 0xa70;
inline constexpr uint32_t kOwnerCategoryOffset = 0x2a0c;
inline constexpr uint32_t kHumanPlayerCategory = 1;
inline constexpr int32_t kPlayerOneSlot = 0;
inline constexpr int32_t kLastPartySlot = 3;
inline constexpr uint32_t kUnitClassOffset = 0xcb;

enum class UnitKind { Other, PlayerOne, OtherPlayer, HumanPlayer };

// Player 1, or a party slot the runtime reports as a live human controller.
constexpr bool IsLocalHuman(UnitKind kind) {
    return kind == UnitKind::PlayerOne || kind == UnitKind::HumanPlayer;
}

// An AI ally is a player-shaped unit in a non-primary party slot with no live human controller on that slot.
constexpr bool IsAiAlly(uint32_t category, int32_t slot, uint8_t class_index) {
    return (category & kHumanPlayerCategory) != 0 && slot > kPlayerOneSlot && slot <= kLastPartySlot &&
           class_index <= 5;
}

// `memory` reads the game's memory: U64(address), U32(address) and S32(address).
template <typename Memory>
UnitKind ClassifyUnit(const Memory& memory, uint64_t unit) {
    if (unit == 0) {
        return UnitKind::Other;
    }
    const uint64_t owner = memory.U64(unit + kUnitOwnerOffset);
    if (owner == 0 || (memory.U32(owner + kOwnerCategoryOffset) & kHumanPlayerCategory) == 0) {
        return UnitKind::Other;
    }
    return memory.S32(unit + kUnitPlayerSlotOffset) == kPlayerOneSlot ? UnitKind::PlayerOne : UnitKind::OtherPlayer;
}

// `slot_human(slot)` tells whether a live human controller owns that party slot.
template <typename Memory, typename SlotHuman>
UnitKind ClassifyUnit(const Memory& memory, uint64_t unit, SlotHuman slot_human) {
    const UnitKind kind = ClassifyUnit(memory, unit);
    if (kind != UnitKind::OtherPlayer) {
        return kind;
    }
    const int32_t slot = memory.S32(unit + kUnitPlayerSlotOffset);
    return slot > kPlayerOneSlot && slot <= kLastPartySlot && slot_human(slot) ? UnitKind::HumanPlayer : kind;
}

// The chara (owner) side of a unit: [owner+0x9b8] is its unit, [owner+0x39e0] the class index.
inline constexpr uint32_t kOwnerUnitOffset = 0x9b8;
inline constexpr uint32_t kOwnerClassOffset = 0x39e0;
inline constexpr uint32_t kElfClass = 2;
inline constexpr uint32_t kSorceressClass = 4;
inline constexpr uint32_t kWizardClass = 5;

template <typename Memory, typename... SlotHuman>
UnitKind ClassifyOwner(const Memory& memory, uint64_t owner, SlotHuman... slot_human) {
    if (owner == 0) {
        return UnitKind::Other;
    }
    const uint64_t unit = memory.U64(owner + kOwnerUnitOffset);
    if (unit == 0 || memory.U64(unit + kUnitOwnerOffset) != owner) {
        return UnitKind::Other;
    }
    return ClassifyUnit(memory, unit, slot_human...);
}

template <typename Memory>
bool IsElf(const Memory& memory, uint64_t owner) {
    return memory.U32(owner + kOwnerClassOffset) == kElfClass;
}

// Infinite Health freezes HP: neither a loss nor a heal reaches a frozen unit.
constexpr int32_t FrozenHealthDelta(bool enabled, bool party_member, int32_t amount) {
    return enabled && party_member ? 0 : amount;
}

inline constexpr int32_t kLowHealthPercent = 20;

constexpr int32_t LowHealth(int32_t max_hp) {
    const int32_t low = static_cast<int32_t>(static_cast<int64_t>(max_hp) * kLowHealthPercent / 100);
    return low < 1 ? 1 : low;
}

// The HP each party slot is held at while Infinite Health is On. A snapshot belongs to one unit and expires when the
// unit stops ticking, so a unit that replaces it (map change, respawn) gets its own.
class FrozenHealth {
public:
    static constexpr size_t kSlots = 4;
    static constexpr int64_t kStaleMs = 250;

    // The HP the unit must have. A dead unit (hp <= 0) drops its snapshot and is left as it is.
    int32_t Hold(int32_t slot, uint64_t unit, int32_t hp, int64_t now_ms) {
        if (slot < 0 || static_cast<size_t>(slot) >= kSlots) {
            return hp;
        }
        Entry& entry = entries_[slot];
        if (hp <= 0) {
            entry = {};
            return hp;
        }
        if (entry.unit != unit || now_ms - entry.seen_ms > kStaleMs) {
            entry = {unit, hp, now_ms};
        }
        entry.seen_ms = now_ms;
        return entry.hp;
    }

    void Set(int32_t slot, uint64_t unit, int32_t hp, int64_t now_ms) {
        if (slot >= 0 && static_cast<size_t>(slot) < kSlots) {
            entries_[slot] = {unit, hp, now_ms};
        }
    }

    void Clear() { entries_ = {}; }

    void ClearSlot(int32_t slot) {
        if (slot >= 0 && static_cast<size_t>(slot) < kSlots) {
            entries_[slot] = {};
        }
    }

private:
    struct Entry {
        uint64_t unit = 0;
        int32_t hp = 0;
        int64_t seen_ms = 0;
    };
    std::array<Entry, kSlots> entries_{};
};

// A hit on a local human player is scaled; heals and everyone else are left alone. A scaled hit stays at least 1 unless the setting is 0%.
constexpr int32_t ScaledDamageTaken(int percent, UnitKind kind, int32_t amount) {
    if (percent >= kDamageTakenOff || !IsLocalHuman(kind) || amount <= 0) {
        return amount;
    }
    if (percent <= 0) {
        return 0;
    }
    const int64_t scaled = static_cast<int64_t>(amount) * percent / 100;
    return scaled < 1 ? 1 : static_cast<int32_t>(scaled);
}

// The hit the game's lethal check weighs against HP: multiplied outside the party, so the hit that empties HP is the
// one the game treats as lethal (death reaction, break). Heals and party members are left alone.
constexpr int32_t MultipliedDamage(int multiplier, UnitKind kind, int32_t amount) {
    if (multiplier <= kDamageMultiplierOff || kind != UnitKind::Other || amount <= 0) {
        return amount;
    }
    if (amount > INT32_MAX / multiplier) {
        return INT32_MAX;
    }
    return amount * multiplier;
}

// While this owner bit is set the game caps every hit at HP - 1, and multi-phase bosses (Kraken arms, Chimera) advance
// their phase only at exactly 1 HP; a part taken to 0 instead stays stuck until the game remakes the stage.
inline constexpr uint32_t kOwnerStateOffset = 0x7fc;
inline constexpr uint32_t kOwnerCannotDie = 0x2000;

constexpr int32_t HeldHpFloor(uint32_t owner_state) {
    return (owner_state & kOwnerCannotDie) != 0 ? 1 : 0;
}

// A multiplied hit on a target the game holds at `floor` HP goes no further than the floor; 0 is no floor.
constexpr int32_t DamageAboveFloor(int32_t multiplied, int32_t amount, int32_t hp, int32_t floor) {
    if (floor <= 0 || multiplied <= hp - floor) {
        return multiplied;
    }
    return amount > hp - floor ? amount : hp - floor;
}

// The HP to give the target just before the game subtracts its own hit, so the hit itself lowers HP to
// hp - amount * multiplier and, when that is `floor` or less, is still the hit that takes it there.
constexpr int32_t MultipliedHpBeforeHit(int multiplier, UnitKind kind, int32_t hp, int32_t amount, int32_t floor = 0) {
    if (multiplier <= kDamageMultiplierOff || kind != UnitKind::Other || amount <= 0 || hp <= 0) {
        return hp;
    }
    const int64_t loss = static_cast<int64_t>(amount) * multiplier;
    const int32_t limit = hp - floor;
    if (loss >= limit) {
        return amount < limit ? floor + amount : hp;
    }
    return static_cast<int32_t>(hp - (loss - amount));
}

// UseMP deducts only when its consume flag is 1; with 0 the cast still succeeds and costs nothing.
constexpr uint32_t ProtectedConsumeFlag(bool enabled, UnitKind kind, uint32_t consume) {
    return enabled && IsLocalHuman(kind) ? 0 : consume;
}

constexpr uint32_t ProtectedAllyConsumeFlag(bool enabled, bool ally, uint32_t consume) {
    return enabled && ally ? 0 : consume;
}

// AddMP's negative deltas are the sustained drain; positive ones (recovery) always go through.
constexpr bool SuppressesManaDelta(bool enabled, UnitKind kind, int32_t delta) {
    return enabled && IsLocalHuman(kind) && delta < 0;
}

constexpr bool SuppressesAllyManaDelta(bool enabled, bool ally, int32_t delta) {
    return enabled && ally && delta < 0;
}

// The endurance event (item durability) carries a signed delta: wear is negative, repair and recovery positive.
constexpr int32_t ProtectedDurabilityDelta(bool enabled, UnitKind kind, int32_t delta) {
    return enabled && IsLocalHuman(kind) && delta < 0 ? 0 : delta;
}

constexpr int32_t ProtectedAllyDurabilityDelta(bool enabled, bool ally, int32_t delta) {
    return enabled && ally && delta < 0 ? 0 : delta;
}

// The respawn consumes a life as `lp - 1`; handing it `lp + 1` for a local human player leaves the count where it was, and the
// player still dies and respawns as always.
constexpr int32_t ProtectedLivesInput(bool enabled, UnitKind kind, int32_t lives) {
    return enabled && IsLocalHuman(kind) ? lives + 1 : lives;
}

// Gold is one value for the whole save: a store that would lower it keeps the old value, a gain goes through.
inline constexpr uint32_t kGoldOffset = 0xaf238;

constexpr int32_t ProtectedGold(bool enabled, int32_t before, int32_t after) {
    return enabled && after < before ? before : after;
}

inline constexpr int32_t kGoldMaximum = 99999999;
inline constexpr int32_t kGoldPerAdd = 1000;

// What Add 1,000 Gold hands to the game's AddGold: the full amount, or what is left below the game's own maximum.
constexpr int32_t GoldIncrease(int32_t current) {
    const int32_t held = current < 0 ? 0 : current;
    const int32_t room = held >= kGoldMaximum ? 0 : kGoldMaximum - held;
    return room < kGoldPerAdd ? room : kGoldPerAdd;
}

// The walk multiplier the game builds from MOVE_UP buffs (1.0 without any) scales the pad-driven walk's speeds and its
// look-ahead alike; Movement Speed scales it for local human players, as a MOVE_UP buff of the same size would.
constexpr float ScaledWalkMultiplier(int movement_speed, UnitKind kind, float multiplier) {
    if (!IsLocalHuman(kind) || movement_speed <= kMovementSpeedOff ||
        !IsListedChoice(kMovementSpeedChoices, movement_speed)) {
        return multiplier;
    }
    return multiplier * static_cast<float>(movement_speed);
}

// The unit's equipment list: its items are worn gear when flagged equipped, with current and maximum durability
// (100 times the displayed value). The list has an owner and a bag once the player's equipment exists.
inline constexpr uint32_t kUnitEquipmentOffset = 0x1e8;
inline constexpr uint32_t kEquipmentOwnerOffset = 0x508;
inline constexpr uint32_t kEquipmentBagOffset = 0x510;
inline constexpr uint32_t kEquipmentSlotLimit = 10;
inline constexpr uint32_t kItemFlagsOffset = 0x40;
inline constexpr uint32_t kItemEquippedFlag = 0x40000000;
inline constexpr uint32_t kItemDurabilityOffset = 0x44;
inline constexpr uint32_t kItemMaxDurabilityOffset = 0x48;

template <typename Memory>
bool EquipmentAvailable(const Memory& memory, uint64_t unit) {
    const uint64_t list = unit + kUnitEquipmentOffset;
    return memory.U64(list + kEquipmentOwnerOffset) != 0 && memory.U64(list + kEquipmentBagOffset) != 0;
}

// Worn gear below its own maximum is restored to that maximum; anything else is left alone.
constexpr bool NeedsDurabilityRefill(uint32_t flags, int32_t current, int32_t maximum) {
    return (flags & kItemEquippedFlag) != 0 && maximum > 0 && current >= 0 && current < maximum;
}

// The Elf's arrow count drops by the amount of a shot; with 0 the shot still goes out and the count stays.
constexpr int32_t ProtectedArrowAmount(bool enabled, UnitKind kind, bool elf, int32_t amount) {
    return enabled && IsLocalHuman(kind) && elf && amount > 0 ? 0 : amount;
}

// The Elf's arrow count is an int at owner+0x3ad4. Infinite Arrows holds it at 10 while the cheat is On.
inline constexpr uint32_t kArrowCountOffset = 0x3ad4;
inline constexpr int32_t kInfiniteArrowCount = 10;

constexpr int32_t HeldArrowCount(bool enabled, UnitKind kind, bool elf, int32_t count) {
    return enabled && IsLocalHuman(kind) && elf ? kInfiniteArrowCount : count;
}

inline constexpr uint32_t kItemUsesOffset = 0x4c;

// A skill item with uses left keeps its count; an empty one is left to the game's own empty handling.
constexpr bool PreservedSkillUse(bool enabled, UnitKind kind, int32_t uses) {
    return enabled && IsLocalHuman(kind) && uses > 0;
}

constexpr bool PreservedAllySkillUse(bool enabled, bool ally, int32_t uses) {
    return enabled && ally && uses > 0;
}

// The equipment bag at [list + kEquipmentBagOffset]: kEquipmentSlotLimit item records of kBagItemSize bytes, indexed the
// way the game's own bag lookup does (an unsigned slot, nothing past the last record).
inline constexpr uint32_t kBagItemSize = 0x54;

constexpr uint64_t BagItem(uint64_t bag, uint32_t slot) {
    return bag != 0 && slot < kEquipmentSlotLimit ? bag + uint64_t{slot} * kBagItemSize : 0;
}

inline constexpr uint32_t kItemEffectCountMask = 0x1e000000;
inline constexpr uint32_t kFirstSkillEffect = 0x1d1;
inline constexpr uint32_t kSkillEffectCount = 0x28;
inline constexpr uint64_t kSkillEffectMask = 0xe362e5f7ffull;

// The game's own skill-item test: a skill effect (0x1d1..0x1f8, the ids in the mask) as the item's first effect.
constexpr bool IsSkillItem(uint32_t flags, uint16_t first_effect) {
    const uint32_t index = static_cast<uint16_t>(first_effect - kFirstSkillEffect);
    return (flags & kItemEffectCountMask) != 0 && index < kSkillEffectCount && ((kSkillEffectMask >> index) & 1) != 0;
}

// The record's skill budget check compares what it owns (levels bought plus points held) with what it may own. While
// the cheat is On, the allowance grows to cover an excess; with no excess it stays what the game computed.
constexpr int32_t SkillAllowance(bool enabled, int32_t base, int32_t bonus, int32_t spent, int32_t available) {
    const int32_t excess = spent + available - (base + bonus);
    return enabled && excess > 0 ? base + excess : base;
}

// The skill purchase stores the points left; a local human player keeps what they had. Earning and refunds never come here.
constexpr int32_t ProtectedSkillPoints(bool enabled, bool local_human, int32_t before, int32_t after) {
    return enabled && local_human && after < before ? before : after;
}

inline constexpr uint32_t kSkillPointsOffset = 0x24; // int16 in the player's save record
inline constexpr uint32_t kSkillPointsMirrorOffset = 0xc8; // the same value on the player's unit
inline constexpr int32_t kSkillPointsMaximum = INT16_MAX;
inline constexpr int32_t kSkillPointsPerAdd = 100;

// What Add 100 Skill Points adds: the full amount, or what is left below the int16 maximum.
constexpr int32_t SkillPointsIncrease(int32_t current) {
    const int32_t held = current < 0 ? 0 : current;
    const int32_t room = held >= kSkillPointsMaximum ? 0 : kSkillPointsMaximum - held;
    return room < kSkillPointsPerAdd ? room : kSkillPointsPerAdd;
}

constexpr int32_t SkillPointsAfterAdd(int32_t current) {
    const int32_t held = current < 0 ? 0 : (current > kSkillPointsMaximum ? kSkillPointsMaximum : current);
    return held + SkillPointsIncrease(held);
}

inline constexpr uint32_t kRecordLevelOffset = 0x26;
inline constexpr uint32_t kRecordClassOffset = 0x27;
inline constexpr uint32_t kRecordXpPoolOffset = 0x4;      // XP waiting for the level bar
inline constexpr uint32_t kRecordXpProgressOffset = 0x8;  // XP in the current level
inline constexpr uint32_t kUnitHpOffset = 0xb0;
inline constexpr uint32_t kUnitLevelOffset = 0xca;
inline constexpr uint32_t kUnitXpOffset = 0xa8;
inline constexpr uint32_t kUnitXpProgressOffset = 0xac;
inline constexpr uint32_t kUnitStatOffset = 0xa4;
inline constexpr uint32_t kLevelXpOffset = 0x24;
inline constexpr int32_t kAbsoluteMaxLevel = 0xfe;
inline constexpr int32_t kLastSkillPointLevel = 0x62;

constexpr int32_t SkillPointsForLevel(int level) {
    return level <= kLastSkillPointLevel ? 1 : 0;
}

// What a pending refill does for Player 1's unit this tick. Nothing is taken from the requests while the unit is dead,
// so the refill waits for the revive; a mana request for a class without mana is dropped.
struct RefillPlan {
    bool fill_health = false;
    bool fill_mana = false;
    bool take_health = false;
    bool take_mana = false;
};

constexpr RefillPlan PlanRefill(bool health_pending, bool mana_pending, uint32_t class_index, bool dead) {
    if (dead) {
        return {};
    }
    const bool has_mana = class_index == kSorceressClass || class_index == kWizardClass;
    return {health_pending, mana_pending && has_mana, health_pending, mana_pending};
}

// A one-time refill that has to reach every local human player. Each unit is served once per round; once the first one
// is served, the others have a short window to tick before the request closes.
class RefillRound {
public:
    static constexpr int64_t kWindowMs = 250;

    bool Served(int32_t slot, uint64_t unit) const {
        return slot < 0 || static_cast<size_t>(slot) >= done_.size() || done_[slot] == unit;
    }

    bool HasServed(int32_t slot) const {
        return slot >= 0 && static_cast<size_t>(slot) < done_.size() && done_[slot] != 0;
    }

    void MarkServed(int32_t slot, uint64_t unit, int64_t now_ms) {
        if (slot < 0 || static_cast<size_t>(slot) >= done_.size()) {
            return;
        }
        if (!started_) {
            started_ = true;
            start_ms_ = now_ms;
        }
        done_[slot] = unit;
    }

    bool Expired(int64_t now_ms) const { return started_ && now_ms - start_ms_ >= kWindowMs; }

    void Reset() {
        started_ = false;
        done_ = {};
    }

private:
    bool started_ = false;
    int64_t start_ms_ = 0;
    std::array<uint64_t, 4> done_{};
};

// The saved settings as a bit per cheat, the form the loader hands to the runtime.
constexpr uint32_t Bit(Cheat cheat) {
    return uint32_t{1} << Index(cheat);
}

inline std::string EnabledCheatsText(uint32_t mask) {
    std::string text;
    for (const CheatInfo& info : kCheats) {
        if ((mask & Bit(info.cheat)) == 0) {
            continue;
        }
        if (!text.empty()) {
            text += ", ";
        }
        text += info.label;
    }
    return text.empty() ? "none" : text;
}

constexpr bool RefillsOnEnable(Cheat cheat) {
    return cheat == Cheat::InfiniteMana || cheat == Cheat::InfiniteDurability;
}

// Cheats that fill a resource when they turn On: the request waits until the game thread can apply it.
class RefillRequests {
public:
    void Request(Cheat cheat) { pending_.fetch_or(Bit(cheat), std::memory_order_relaxed); }
    void Cancel(Cheat cheat) { pending_.fetch_and(~Bit(cheat), std::memory_order_relaxed); }
    void Clear() { pending_.store(0, std::memory_order_relaxed); }
    bool Pending(Cheat cheat) const { return (pending_.load(std::memory_order_relaxed) & Bit(cheat)) != 0; }

    // True once per request.
    bool Take(Cheat cheat) { return (pending_.fetch_and(~Bit(cheat), std::memory_order_relaxed) & Bit(cheat)) != 0; }

private:
    std::atomic<uint32_t> pending_{0};
};

// Presses of a menu action that the game thread has not carried out yet; one press is one request.
class ActionRequests {
public:
    void Request(Action action) { counts_[Index(action)].fetch_add(1, std::memory_order_relaxed); }
    void Clear() {
        for (std::atomic<uint32_t>& count : counts_) {
            count.store(0, std::memory_order_relaxed);
        }
    }
    bool Pending(Action action) const { return counts_[Index(action)].load(std::memory_order_relaxed) != 0; }

    // True once per request.
    bool Take(Action action) {
        std::atomic<uint32_t>& count = counts_[Index(action)];
        uint32_t seen = count.load(std::memory_order_relaxed);
        while (seen != 0 && !count.compare_exchange_weak(seen, seen - 1, std::memory_order_relaxed)) {
        }
        return seen != 0;
    }

private:
    std::array<std::atomic<uint32_t>, kActionCount> counts_{};
};

} // namespace dcp::cheats
