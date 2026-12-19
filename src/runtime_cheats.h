/* The cheat state shared by the in-game menu (video core) and the game hooks. */
#ifndef DCP_RUNTIME_CHEATS_H
#define DCP_RUNTIME_CHEATS_H

#include <stddef.h>
#include <stdint.h>

#include "feature_sites.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Called once, after the launcher: `saved_mask` is dcp_saved_cheats(), `experience_multiplier` is
 * dcp_saved_experience_multiplier(), `movement_speed` is dcp_saved_movement_speed(), `damage_taken` is
 * dcp_saved_damage_taken() and `damage_multiplier` is dcp_saved_damage_multiplier(), the start of this game session.
 * Starting clears every override the menu made. */
#ifdef __cplusplus
void runtime_cheats_start(unsigned saved_mask, int experience_multiplier, int movement_speed = 1, int damage_taken = 100,
                          int damage_multiplier = 1);
#else
void runtime_cheats_start(unsigned saved_mask, int experience_multiplier, int movement_speed, int damage_taken,
                          int damage_multiplier);
#endif

/* Online Play on (runtime_online_play_enabled) locks every cheat Off for the whole process: saved values, the menu,
 * refills and actions. Set before runtime_cheats_start; turning it on also clears what is already set. */
void runtime_cheats_set_online(int online);
int runtime_cheats_online_locked(void);

/* The Experience Multiplier this session (1 = Off, 2, 5 or 10): the saved value, or the menu's change of it. */
int runtime_cheat_experience_multiplier(void);

/* The F10 menu's Experience Multiplier: moves to the next value for this session and returns it. */
int runtime_cheat_experience_cycle(void);

/* Damage Taken this session as a percentage (100 = Off, 75, 50, 25 or 0): the saved value, or the menu's change of it. */
int runtime_cheat_damage_taken(void);

/* The F10 menu's Damage Taken: moves to the next value for this session and returns it. */
int runtime_cheat_damage_taken_cycle(void);

/* The Damage Multiplier this session (1 = Off, 2, 5, 10 or 100): the saved value, or the menu's change of it. */
int runtime_cheat_damage_multiplier(void);

/* The F10 menu's Damage Multiplier: moves to the next value for this session and returns it. */
int runtime_cheat_damage_multiplier_cycle(void);

/* Movement Speed this session (1 = Off, 2 or 4): the saved value, or the menu's change of it. */
int runtime_cheat_movement_speed(void);

/* The F10 menu's Movement Speed: moves to the next value for this session and returns it. */
int runtime_cheat_movement_cycle(void);

/* 1 for Player 1 or a party slot a joined local player controls. The loader sets runtime_cheat_seat_human. */
void runtime_cheats_set_slot_human(int (*is_human)(int slot));
int runtime_cheat_slot_human(int slot);
/* The game's own party seat: owned locally and controlled by a player (known after Player 1's first tick). */
int runtime_cheat_seat_human(int slot);

/* The Kraken fix answered a tentacle's null mast handle: the trace says so a few times per fight. */
void runtime_kraken_null_mast(uint64_t tentacle);

/* Writes the latest Kraken fight state into `out` for the crash report and returns 1, or returns 0 when no Kraken fight
 * was seen. Reads atomics only. */
int runtime_kraken_crash_context(char *out, size_t size);

/* Called with each player unit on its per-tick update while the cheat hooks are in (offline); observe only. The loader
 * sets this (Discord presence reads class and level through it). */
void runtime_cheats_set_player_observer(void (*observe)(uint64_t unit));
void runtime_cheat_observe_player(uint64_t unit);

/* 1 when the cheat (a dcp::cheats::Cheat value) is on: the saved value, or the menu's override of it this session. */
int runtime_cheat_enabled(int cheat);

/* A cheat, a multiplier or an action has just changed gameplay. The hooks call it only where the game's value actually
 * differs; the loader's sink ends the session's competitive standing. Nothing happens while Online Play locks cheats.
 * The _by forms also say who gained (runtime_integrity.h marks only them): one unit (or its owner), one character's record,
 * the save's shared resources (gold), or the local party (a multiplier on what every human seat earns). */
void runtime_cheat_used(void);
void runtime_cheat_used_by(uint64_t unit_or_owner);
void runtime_cheat_used_record(uint64_t record);
void runtime_cheat_used_shared(void);
void runtime_cheat_used_party(void);
void runtime_cheats_set_use_sink(void (*sink)(void));
enum { CHEAT_BENEFIT_UNIT, CHEAT_BENEFIT_SHARED, CHEAT_BENEFIT_PARTY, CHEAT_BENEFIT_RECORD };
void runtime_cheats_set_benefit_sink(void (*sink)(int benefit, uint64_t beneficiary));

/* 1 once after a cheat that fills a resource (Infinite Mana, Durability) turned On, from the launcher's value at
 * the start or from the menu; the game thread asks when it holds a local human unit and fills it when this says 1. */
int runtime_cheat_take_refill(int cheat);

/* One bit per cheat (dcp_cheats.h Bit) whose refill request is waiting; cheap enough for a per-tick hook. */
unsigned runtime_cheat_refills_pending(void);

/* The in-game menu's one-shot actions (dcp::cheats::Action). A request waits for the game thread, which takes it once
 * and runs it on Player 1's unit; leaving the menu drops what has not run. */
void runtime_cheat_action(int action);
int runtime_cheat_action_pending(int action);
int runtime_cheat_take_action(int action);
void runtime_cheat_clear_actions(void);

/* The in-game menu's toggle. Only this session changes; nothing is written to the settings file. */
void runtime_cheat_toggle(int cheat);

/* What the log says about the cheats, once the saved settings are in effect; build_has_hooks is the build's native
 * cheat support. Online Play wins on every build. */
#define RUNTIME_CHEATS_ONLINE_LOCKED 0 /* "Cheats: disabled for Online Play" */
#define RUNTIME_CHEATS_UNAVAILABLE 1   /* "Cheats: enabled: none": the build has no cheat hooks */
#define RUNTIME_CHEATS_LISTED 2        /* the enabled cheats, Experience Multiplier, Damage Taken, Damage Multiplier and Movement Speed */
int runtime_cheats_log_state(int build_has_hooks);

/* 1 when the native cheat hooks go in: the build has them and Online Play is off. */
int runtime_cheats_hooks_wanted(int build_has_hooks);

/* The native hooks the cheats need: the room for their stubs, and the installation on the loaded image (before its
 * relocations are made executable). 0 when the image is not the supported v1.03: the game then runs without cheats. */
size_t runtime_cheat_hooks_stub_bytes(void);
int runtime_cheat_hooks_install(uint8_t *image, uint64_t size, uint64_t entry, uint8_t *stubs, size_t stubs_size);
/* The same for a supported build whose sites a locator found (feature_sites.h): every hook and function must install and
 * the layout must match the handlers, or nothing is installed. */
int runtime_cheat_hooks_install_located(uint8_t *image, uint64_t size, uint64_t entry, const DcpCheatSites *sites,
                                        uint8_t *stubs, size_t stubs_size);

/* 1 when the cheat hooks are installed on the loaded image; the in-game menu offers cheats only then. */
int runtime_cheats_available(void);
void runtime_cheats_set_available(int available);

#ifdef __cplusplus
}
#endif

#endif
