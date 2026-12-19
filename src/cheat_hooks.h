// The native hooks behind the cheats: tables for CUSA10454 1.00, located sites for the other builds. The handlers are
// exposed for the tests.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "boss_trace.h"
#include "feature_sites.h"
#include "guest_hook.h"
#include "kraken_trace.h"

namespace dcp::cheats {

// The one supported image (the boot image built from the eboot with SHA-256 f9bff150...3508a).
inline constexpr GuestImageId kSupportedImage{0x11f8060, 0x54c690};

void GUEST_HOOK_ABI HealthDamageHook(GuestRegs* regs);
void GUEST_HOOK_ABI LethalCheckHook(GuestRegs* regs);
void GUEST_HOOK_ABI ManaCostHook(GuestRegs* regs);
void GUEST_HOOK_ABI ManaDrainHook(GuestRegs* regs);
void GUEST_HOOK_ABI ArrowHook(GuestRegs* regs);
void GUEST_HOOK_ABI SkillPointsHook(GuestRegs* regs);
void GUEST_HOOK_ABI SkillUseHook(GuestRegs* regs);
void GUEST_HOOK_ABI SkillUseMirrorHook(GuestRegs* regs);
void GUEST_HOOK_ABI SkillItemWearHook(GuestRegs* regs);
void GUEST_HOOK_ABI SkillBudgetHook(GuestRegs* regs);
void GUEST_HOOK_ABI PlayerTickHook(GuestRegs* regs);
void GUEST_HOOK_ABI DurabilityHook(GuestRegs* regs);
void GUEST_HOOK_ABI LivesHook(GuestRegs* regs);
void GUEST_HOOK_ABI MovementHook(GuestRegs* regs);
void GUEST_HOOK_ABI ExperienceHook(GuestRegs* regs);

// The game functions the refills and the menu's actions call; set from the image when the hooks are installed,
// replaced in the tests. gold_context is the object AddGold and GetGold take, found from a player's unit; save_record
// is that player's save record (Player 1's for slot 0).
struct GuestFunctions {
    uint8_t(GUEST_HOOK_ABI* is_dead)(uint64_t owner) = nullptr;
    void(GUEST_HOOK_ABI* refill)(uint64_t unit, uint32_t health, uint32_t mana, uint32_t only_below_max) = nullptr;
    uint64_t(GUEST_HOOK_ABI* gold_context)(uint64_t unit) = nullptr;
    int32_t(GUEST_HOOK_ABI* get_gold)(uint64_t context) = nullptr;
    void(GUEST_HOOK_ABI* add_gold)(uint64_t context, int32_t amount) = nullptr;
    uint8_t(GUEST_HOOK_ABI* equipment_count)(uint64_t list) = nullptr;
    uint64_t(GUEST_HOOK_ABI* equipment_item)(uint64_t list, int32_t index) = nullptr;
    uint8_t(GUEST_HOOK_ABI* is_gear)(uint64_t item) = nullptr;
    void(GUEST_HOOK_ABI* set_durability)(uint64_t list, int32_t index, int32_t durability) = nullptr;
    uint64_t(GUEST_HOOK_ABI* save_record)(uint64_t unit) = nullptr;
    int32_t(GUEST_HOOK_ABI* record_mode)(uint64_t record) = nullptr;
    uint8_t(GUEST_HOOK_ABI* record_stage)(uint64_t record) = nullptr;
    int32_t(GUEST_HOOK_ABI* max_level)(int32_t mode, int32_t stage, int32_t hard) = nullptr;
    uint64_t(GUEST_HOOK_ABI* level_entry)(int32_t class_index, int32_t level) = nullptr;
    int32_t(GUEST_HOOK_ABI* level_pattern)(uint64_t record) = nullptr;
    void(GUEST_HOOK_ABI* set_level)(uint64_t record, uint32_t level) = nullptr;
    void(GUEST_HOOK_ABI* write_stats)(uint64_t record, int32_t pattern, int32_t arg2, int32_t level,
                                      int32_t arg1) = nullptr;
    int64_t (*now_ms)() = nullptr;
    uint64_t(GUEST_HOOK_ABI* game_context)(uint64_t unit) = nullptr;
    // Offset of the signed 16-bit current MP the refill raises; 0 when the build's fill function was not verified.
    uint32_t mana_offset = 0;
};
void SetGuestFunctions(const GuestFunctions& functions);

// How many diagnostics the unverified mana layout produced since the functions were set: at most one.
uint32_t ManaLayoutNotices();

// The current-MP and maximum-MP offsets the fill function's own mana half encodes: a bounded read of the function's
// first bytes that must hold the game's mana sequence exactly once, with the current MP read and written at one offset.
struct FillManaLayout {
    uint32_t current = 0;
    uint32_t maximum = 0;
};
std::optional<FillManaLayout> ReadFillManaLayout(const uint8_t* function, size_t available);

// The Chimera fight trace: the image the class names lie in and where its lines go. Setting it clears the trace.
void ConfigureBossTrace(uint64_t image_begin, uint64_t image_end, bosstrace::ChimeraTrace::Sink sink);
void PrintBossTraceLine(const char* line);

// The Kraken fight trace: the image bounds, whether the tentacle layout is the one the trace reads, and where its lines
// go. Setting it clears the trace.
void ConfigureKrakenTrace(uint64_t image_begin, uint64_t image_end, bool mast_layout, krakentrace::KrakenTrace::Sink sink);

// A tentacle's null mast handle was answered by the Kraken fix (kraken_fix.h); at most a few lines per fight.
void NoteKrakenNullMast(uint64_t tentacle);

// The latest Kraken fight state for the crash report; false when no fight was seen. Lock-free.
bool KrakenCrashContext(char* out, size_t size);

std::span<const GuestHook> Hooks();

// The hook table at the sites a locator found; the originals of the call and jump hooks are the image's own.
std::vector<GuestHook> HooksAt(const uint32_t (&offsets)[DCP_CHEAT_HOOKS], const uint8_t* image, uint64_t size);

// The image offsets of the game functions in the order of DcpCheatFunction, for the one supported static image.
struct FunctionOffsets {
    uint64_t at[DCP_CHEAT_FUNCTIONS];
};
FunctionOffsets StaticFunctionOffsets();

// Whether the displacements a build's own instructions encode are the ones the handlers use; `mismatch` names the first
// field that differs.
bool LayoutMatches(const uint32_t (&layout)[DCP_LAYOUT_COUNT], std::string* mismatch = nullptr);

} // namespace dcp::cheats
